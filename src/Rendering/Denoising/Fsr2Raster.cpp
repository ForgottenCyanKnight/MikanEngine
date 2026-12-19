#include "Rendering/Denoising/FsrCompute.h"

#if MIKAN_ENABLE_RASTER_FSR2
#include "RasterDepthInput.h"
#if MIKAN_ENABLE_FSR31
#include "Fsr31Backend.h"
#endif
#include "Core/Log.h"
#include "Core/EngineCommandLine.h"
#include "Core/VulkanContext.h"
#include "Core/VulkanGpuProfiler.h"
#include "Core/EngineGlobal.h"
#include "Core/VulkanManager.h"
#include "Rendering/RendererBase.h"
#include <ffx_fsr2.h>
#include <vk/ffx_fsr2_vk.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>
#endif

namespace Rendering {

#if MIKAN_ENABLE_RASTER_FSR2

const char* GetRasterFsr2UnavailableReason()
{
    if (!g_Device) return "FSR 2 device pending";
    if (g_VulkanApiVersion < VK_API_VERSION_1_1) return "FSR 2 needs Vulkan 1.1";
    VkPhysicalDeviceFeatures features{};
    vkGetPhysicalDeviceFeatures(g_PhysicalDevice, &features);
    if (!features.shaderStorageImageExtendedFormats || !features.shaderStorageImageWriteWithoutFormat)
        return "FSR 2 needs storage image features";

    for (auto format : {VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16_SFLOAT,
                        VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R16_SFLOAT, VK_FORMAT_R32_SFLOAT,
                        VK_FORMAT_R32_UINT, VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM,
                        VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16_SNORM}) {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(g_PhysicalDevice, format, &properties);
        const auto required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
            (format == VK_FORMAT_R16_SNORM ? VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT
                                           : VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT);
        if ((properties.optimalTilingFeatures & required) != required) return "FSR 2 needs storage image formats";
    }
    return nullptr;
}

struct FsrCompute::State {
    VkExtent2D render{}, output{};
    FfxFsr2Context context{};
    std::vector<char> scratch;
    bool created = false;
    bool initialized = false;
    bool reset = true;
    bool loggedFailure = false;
    VulkanImage result;
#if MIKAN_ENABLE_FSR31
    VulkanImage dilatedDepth, dilatedMotion, reconstructedDepth;
    std::unique_ptr<Fsr31Backend> upscaler;
    struct Generation {
        VulkanImage depth, motion, previous, flow, sceneChange, output;
        Fsr31Generator sdk;
        const char* issue=nullptr;
        bool initialized=false;
    };
    std::unique_ptr<Generation> generation;
#endif
    const char* name = "FSR2";
    size_t frameIndex = 0;
    glm::mat4 previousView{1.0f}, previousProjection{1.0f};
    uint64_t lastFrameSerial = 0;
    std::chrono::steady_clock::time_point lastDispatch{};

    ~State()
    {
        if (created) ffxFsr2ContextDestroy(&context);
    }
};

namespace {
constexpr auto ReadLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

VkImageMemoryBarrier Transition(VkImage image, VkImageLayout from, VkImageLayout to,
                                VkAccessFlags source, VkAccessFlags destination)
{
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = source;
    barrier.dstAccessMask = destination;
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return barrier;
}
}

FsrCompute::FsrCompute() = default;
FsrCompute::~FsrCompute() = default;

const char* FsrCompute::UnavailableReason(Version version)
{
    if (version == Version::Fsr2) return GetRasterFsr2UnavailableReason();
#if MIKAN_ENABLE_FSR31
    if (GetRasterFsr2UnavailableReason()) return "FSR3.1 STORAGE UNSUPPORTED";
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(g_PhysicalDevice, &properties);
    const auto& limits = properties.limits;
    if (limits.maxComputeWorkGroupInvocations < 256 || limits.maxComputeWorkGroupSize[0] < 256 ||
        limits.maxPerStageDescriptorStorageImages < 7 || limits.maxDescriptorSetStorageImages < 7)
        return "FSR3.1 COMPUTE LIMIT";
    VkFormatProperties formats{};
    vkGetPhysicalDeviceFormatProperties(g_PhysicalDevice, VK_FORMAT_R32G32B32A32_SFLOAT, &formats);
    constexpr auto required = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if ((formats.optimalTilingFeatures & required) != required) return "FSR3.1 RGBA32F UNSUPPORTED";
    return nullptr;
#else
    return "FSR3.1 NOT BUILT";
#endif
}

bool FsrCompute::Init(VkExtent2D render, VkExtent2D output, Version version)
{
    if (UnavailableReason(version) || render.width < 2 || render.height < 2 ||
        std::max(render.width, render.height) < 64 ||
        render.width > output.width || render.height > output.height) return false;
    auto state = std::make_unique<State>();
    state->render = render;
    state->output = output;
    const auto makeImage = [](VulkanImage& image, VkExtent2D size, VkFormat format, VkImageUsageFlags extra = 0) {
        return image.Create(size.width, size.height, format, VK_IMAGE_TILING_OPTIMAL,
                            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | extra,
                            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) &&
               image.CreateView(format, VK_IMAGE_ASPECT_COLOR_BIT);
    };
    if (!makeImage(state->result, output, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) return false;

#if MIKAN_ENABLE_FSR31
    if (version == Version::Fsr31) {
        // The standalone 3.1 upscaler needs three external working images.
        // Keep them with the history, never shared with another view or FSR 2.
        if (!makeImage(state->dilatedDepth, render, VK_FORMAT_R32_SFLOAT, VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
            !makeImage(state->dilatedMotion, render, VK_FORMAT_R16G16_SFLOAT, VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
            !makeImage(state->reconstructedDepth, render, VK_FORMAT_R32_UINT, VK_IMAGE_USAGE_TRANSFER_DST_BIT)) return false;
        state->name = "FSR3.1";
        state->upscaler = std::make_unique<Fsr31Backend>();
        if (const int error = state->upscaler->Init(g_Device, g_PhysicalDevice, render, output)) {
            LOGW("[FSR3.1] Vulkan context creation failed (%d)", error);
            return false;
        }
        m_State = std::move(state);
        LOGI("[FSR3.1] Ready %ux%u -> %ux%u", render.width, render.height, output.width, output.height);
        return true;
    }
#endif
    state->scratch.resize(ffxFsr2GetScratchMemorySizeVK(g_PhysicalDevice));
    FfxFsr2ContextDescription info{};
    info.flags = FFX_FSR2_ENABLE_HIGH_DYNAMIC_RANGE | FFX_FSR2_ENABLE_AUTO_EXPOSURE;
    info.maxRenderSize = {render.width, render.height};
    info.displaySize = {output.width, output.height};
    info.device = ffxGetDeviceVK(g_Device);
    const auto interfaceResult = ffxFsr2GetInterfaceVK(&info.callbacks, state->scratch.data(), state->scratch.size(),
                                                       g_PhysicalDevice, vkGetDeviceProcAddr);
    if (interfaceResult != FFX_OK) {
        LOGW("[FSR2] Vulkan interface initialization failed (%d)", int(interfaceResult));
        return false;
    }
    const auto createResult = ffxFsr2ContextCreate(&state->context, &info);
    if (createResult != FFX_OK) {
        LOGW("[FSR2] Context creation failed (%d)", int(createResult));
        return false;
    }
    state->created = true;

    m_State = std::move(state);
    LOGI("[FSR2] Ready %ux%u -> %ux%u", render.width, render.height, output.width, output.height);
    return true;
}

glm::vec2 FsrCompute::Jitter(uint32_t index) const
{
    if (!m_State) return {};
    const auto& state = *m_State;
#if MIKAN_ENABLE_FSR31
    if (state.upscaler) {
        glm::vec2 offset{};
        state.upscaler->Jitter(index, offset.x, offset.y);
        return offset * 2.0f / glm::vec2(state.render.width, state.render.height);
    }
#endif
    const int phase = ffxFsr2GetJitterPhaseCount(int(state.render.width), int(state.output.width));
    glm::vec2 offset{};
    ffxFsr2GetJitterOffset(&offset.x, &offset.y, int(index % uint32_t(std::max(phase, 1))), phase);
    // Raster targets use a positive-height Vulkan viewport, so both NDC axes
    // increase with pixel coordinates. The camera projection already flips Y.
    return offset * 2.0f / glm::vec2(state.render.width, state.render.height);
}

void FsrCompute::ResetHistory()
{
    if (m_State) m_State->reset = true;
}

FsrCompute::Image FsrCompute::Record(VkCommandBuffer cmd, const Frame& frame, VkImage deviceDepth, float cameraCutDistance, Generated* midpoint)
{
    if (!m_State || !deviceDepth || !frame.color.image || !frame.depth || !frame.motion.image) return {};
    auto& state = *m_State;
    ++state.frameIndex;
    const auto writable = Transition(state.result.GetImage(), state.initialized ? ReadLayout : VK_IMAGE_LAYOUT_UNDEFINED,
                                     VK_IMAGE_LAYOUT_GENERAL, state.initialized ? VK_ACCESS_SHADER_READ_BIT : 0,
                                     VK_ACCESS_SHADER_WRITE_BIT);
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &writable);

    const auto wrap = [&](const Image& image, VkExtent2D size, FfxResourceStates access) {
        return ffxGetTextureResourceVK(&state.context, image.image, image.view, size.width, size.height,
                                       image.format, nullptr, access);
    };
    const Image result{state.result.GetImage(), state.result.GetView(), VK_FORMAT_R16G16B16A16_SFLOAT};
    FfxFsr2DispatchDescription dispatch{};
    dispatch.renderSize = {state.render.width, state.render.height};
    dispatch.motionVectorScale = {-float(state.render.width), -float(state.render.height)};
    dispatch.jitterOffset = {frame.clipJitter.x * float(state.render.width) * 0.5f,
                             frame.clipJitter.y * float(state.render.height) * 0.5f};
    const auto now = std::chrono::steady_clock::now();
    const float delta = Core::headlessFrameSeconds > 0.0f ? Core::headlessFrameSeconds * 1000.f :
        state.initialized ?
        std::chrono::duration<float, std::milli>(now - state.lastDispatch).count() : 16.667f;
    dispatch.frameTimeDelta = std::clamp(delta, 1.0f, 100.0f);
    dispatch.preExposure = 1.0f;
    dispatch.enableSharpening = frame.enableSharpening;
    dispatch.sharpness = 0.2f;
    const auto& projection = frame.projection;
    // FSR 2 linearizes the exact depth texture it receives. Solve the camera's
    // perspective projection at device depth 0 and 1, even for cameras built
    // with GLM's [-1, 1] perspective and then clipped by Vulkan to [0, 1].
    dispatch.cameraNear = projection[3][2] / projection[2][2];
    dispatch.cameraFar = projection[3][2] / (projection[2][2] + 1.0f);
    dispatch.cameraFovAngleVertical = 2.0f * std::atan(1.0f / std::abs(projection[1][1]));
    dispatch.viewSpaceToMetersFactor = 1.0f;
    const uint64_t frameSerial = GetCurrentFrameSerial();
    const auto previousCamera = glm::inverse(state.previousView);
    const auto camera = glm::inverse(frame.view);
    // Keep history across slow consecutive frames. A skipped dispatch, resume
    // after a long pause, or camera cut invalidates the reprojection instead.
    dispatch.reset = state.reset || frame.reset || frameSerial != state.lastFrameSerial + 1 ||
                     delta > 1000.0f ||
                     glm::distance(glm::vec3(previousCamera[3]), glm::vec3(camera[3])) > cameraCutDistance ||
                     glm::dot(glm::normalize(glm::vec3(previousCamera[2])),
                              glm::normalize(glm::vec3(camera[2]))) < 0.5f ||
                     projection != state.previousProjection;

    const auto error = [&]() -> int {
#if MIKAN_ENABLE_FSR31
        if (state.upscaler) {
            Core::VulkanGpuScope timing(cmd, "fsr31.reconstruct");
            // The SDK restores external UAVs to GENERAL on unregister.
            if (!state.initialized) {
                for (auto* image : {&state.dilatedDepth, &state.dilatedMotion, &state.reconstructedDepth}) {
                    const auto barrier = Transition(image->GetImage(), VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
                    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                        0, 0, nullptr, 0, nullptr, 1, &barrier);
                }
            }
            return state.upscaler->Record({cmd, frame.color.image, deviceDepth, frame.motion.image, result.image, frame.color.format,
                state.dilatedDepth.GetImage(), state.dilatedMotion.GetImage(), state.reconstructedDepth.GetImage(),
                dispatch.jitterOffset.x, dispatch.jitterOffset.y, dispatch.frameTimeDelta, dispatch.cameraNear,
                dispatch.cameraFar, dispatch.cameraFovAngleVertical, dispatch.sharpness, dispatch.reset, dispatch.enableSharpening});
        }
#endif
        Core::VulkanGpuScope timing(cmd, "fsr2.reconstruct");
        dispatch.commandList = ffxGetCommandListVK(cmd);
        dispatch.color = wrap(frame.color, state.render, FFX_RESOURCE_STATE_COMPUTE_READ);
        dispatch.depth = wrap({deviceDepth, frame.depth, VK_FORMAT_R32_SFLOAT},
                              state.render, FFX_RESOURCE_STATE_COMPUTE_READ);
        dispatch.motionVectors = wrap(frame.motion, state.render, FFX_RESOURCE_STATE_COMPUTE_READ);
        dispatch.output = wrap(result, state.output, FFX_RESOURCE_STATE_UNORDERED_ACCESS);
        return ffxFsr2ContextDispatch(&state.context, &dispatch);
    }();
    const auto outputReady = Transition(result.image, VK_IMAGE_LAYOUT_GENERAL, ReadLayout,
                                       VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &outputReady);
    state.initialized = true;
    state.previousView = frame.view;
    state.previousProjection = projection;
    state.lastFrameSerial = frameSerial;
    state.lastDispatch = now;
    state.reset = error != FFX_OK;
    if (error != FFX_OK && !state.loggedFailure) {
        LOGW("[%s] Dispatch failed (%d); using the current HDR frame", state.name, error);
        state.loggedFailure = true;
    }
    if (state.frameIndex == 1 && error == FFX_OK) LOGI("[%s] First dispatch succeeded", state.name);
#if MIKAN_ENABLE_FSR31
    if (!midpoint) state.generation.reset();
    if (midpoint && error == FFX_OK) {
        if (!state.generation) {
            state.generation = std::make_unique<State::Generation>();
            auto& fg = *state.generation;
            auto prepare = [&]() -> const char* {
                VkPhysicalDeviceProperties props{};
                vkGetPhysicalDeviceProperties(g_PhysicalDevice, &props);
                if (props.limits.maxPerStageDescriptorStorageImages < 14 ||
                    props.limits.maxComputeWorkGroupInvocations < 256 ||
                    props.limits.maxComputeWorkGroupSize[0] < 256) return "FG DEVICE LIMIT";
                if (std::min(state.output.width,state.output.height)<64) return "FG SIZE LIMIT";
                auto make = [](VulkanImage& image, VkExtent2D size, VkFormat format) {
                    VkFormatProperties properties{};
                    vkGetPhysicalDeviceFormatProperties(g_PhysicalDevice, format, &properties);
                    constexpr auto required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
                    return (properties.optimalTilingFeatures & required)==required &&
                        image.Create(size.width,size.height,format,VK_IMAGE_TILING_OPTIMAL,
                            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) && image.CreateView(format,VK_IMAGE_ASPECT_COLOR_BIT);
                };
                const VkExtent2D blocks{(state.output.width+7)/8,(state.output.height+7)/8};
                if (!make(fg.depth,state.render,VK_FORMAT_R32_SFLOAT) ||
                    !make(fg.previous,state.render,VK_FORMAT_R32_UINT) ||
                    !make(fg.motion,state.render,VK_FORMAT_R16G16_SFLOAT) ||
                    !make(fg.sceneChange,{3,1},VK_FORMAT_R32_UINT) ||
                    !make(fg.flow,blocks,VK_FORMAT_R16G16_SINT) ||
                    !make(fg.output,state.output,VK_FORMAT_R16G16B16A16_SFLOAT)) return "FG IMAGE FAILED";
                if (int e=fg.sdk.Init(g_Device,g_PhysicalDevice,state.render,state.output)) {
                    LOGW("[FSR FG] Context creation failed (%d)",e);
                    return "FG SDK FAILED";
                }
                return nullptr;
            };
            fg.issue=prepare();
        }
        auto& fg=*state.generation;
        if (!fg.issue) {
            Core::VulkanGpuScope timing(cmd, "vox.fg");
            // The SDK restores external UAVs to GENERAL. The output alone
            // is sampled by the display pass between dispatches.
            for (auto* image : {&fg.depth,&fg.motion,&fg.previous,&fg.flow,&fg.sceneChange,&fg.output}) {
                if (fg.initialized && image != &fg.output) continue;
                auto b=Transition(image->GetImage(),fg.initialized ? ReadLayout : VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_GENERAL,fg.initialized ? VK_ACCESS_SHADER_READ_BIT : 0,
                    VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
                vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&b);
            }
            const bool restart=dispatch.reset || !fg.initialized;
            const int e=fg.sdk.Record({cmd,frame.color.image,deviceDepth,frame.motion.image,result.image,frame.color.format,
                {},{},{},dispatch.jitterOffset.x,dispatch.jitterOffset.y,dispatch.frameTimeDelta,
                dispatch.cameraNear,dispatch.cameraFar,dispatch.cameraFovAngleVertical,0.f,restart,false},
                {fg.depth.GetImage(),fg.motion.GetImage(),fg.previous.GetImage(),fg.flow.GetImage(),
                 fg.sceneChange.GetImage(),fg.output.GetImage()},frameSerial);
            auto ready=Transition(fg.output.GetImage(),VK_IMAGE_LAYOUT_GENERAL,ReadLayout,
                VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                0,0,nullptr,0,nullptr,1,&ready);
            if (e) {
                LOGW("[FSR FG] Dispatch failed (%d)",e);
                fg.issue="FG DISPATCH FAILED";
            } else if (!restart) {
                midpoint->image={fg.output.GetImage(),fg.output.GetView(),result.format};
            } else LOGI("[FSR FG] Primed %ux%u",state.output.width,state.output.height);
            fg.initialized=true;
        }
        midpoint->issue=fg.issue;
    }
#else
    if (midpoint) midpoint->issue="FG NOT BUILT";
#endif
    return error == FFX_OK ? result : Image{};
}

#else

struct FsrCompute::State {};
FsrCompute::FsrCompute() = default;
FsrCompute::~FsrCompute() = default;
const char* GetRasterFsr2UnavailableReason() { return "FSR 2 absent from this build"; }
const char* FsrCompute::UnavailableReason(Version v) { return v == Version::Fsr31 ? "FSR3.1 NOT BUILT" : GetRasterFsr2UnavailableReason(); }
bool FsrCompute::Init(VkExtent2D, VkExtent2D, Version) { return false; }
glm::vec2 FsrCompute::Jitter(uint32_t) const { return {}; }
void FsrCompute::ResetHistory() {}
FsrCompute::Image FsrCompute::Record(VkCommandBuffer, const Frame&, VkImage, float, Generated*) { return {}; }

#endif

struct Fsr2Raster::State {
    FsrCompute sdk;
#if MIKAN_ENABLE_RASTER_FSR2
    RasterDepthInput depth;
#endif
};
Fsr2Raster::Fsr2Raster() = default;
Fsr2Raster::~Fsr2Raster() = default;
bool Fsr2Raster::Init(VkExtent2D render, VkExtent2D output)
{
#if MIKAN_ENABLE_RASTER_FSR2
    auto state = std::make_unique<State>();
    if (!state->sdk.Init(render, output) || !state->depth.Init(render)) return false;
    m_State = std::move(state);
    return true;
#else
    return false;
#endif
}
glm::vec2 Fsr2Raster::Jitter(uint32_t index) const
{
    return m_State ? m_State->sdk.Jitter(index) : glm::vec2(0);
}
void Fsr2Raster::ResetHistory()
{
    if (m_State) m_State->sdk.ResetHistory();
}
Fsr2Raster::Image Fsr2Raster::Record(VkCommandBuffer cmd, const Frame& frame)
{
#if MIKAN_ENABLE_RASTER_FSR2
    if (!m_State || !frame.color.image || !frame.depth || !frame.motion.image) return {};
    auto& depth = m_State->depth;
    depth.Record(cmd, frame.depth, "fsr2.depth");
    auto input = frame;
    input.depth = depth.GetView();
    return m_State->sdk.Record(cmd, input, depth.GetImage());
#else
    return {};
#endif
}

bool IsRasterFsr2Supported() { return GetRasterFsr2UnavailableReason() == nullptr; }

}
