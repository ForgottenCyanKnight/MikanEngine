#include "Rendering/Denoising/NssRaster.h"

#if MIKAN_ENABLE_RASTER_NSS
#include "RasterDepthInput.h"
#include "Core/Log.h"
#include "Core/VulkanManager.h"

#define FFX_CPU
#include <ffx_api/ffx_nss.h>
#include <ffx_api/vk/ffx_api_vk.h>

#include <array>
#include <chrono>
#include <cmath>
#endif

namespace Rendering {

#if MIKAN_ENABLE_RASTER_NSS
namespace {
const char* s_UnavailableReason = "NSS device pending";
bool s_Emulated = false;
bool s_Fp16Enabled = false;
constexpr VkFormat kColorFormat = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
constexpr auto kOutputUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                              VK_IMAGE_USAGE_TRANSFER_DST_BIT;
constexpr auto kRead = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto kWrite = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
constexpr auto kReadStages = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;

FfxApiResource Wrap(VkImage image, VkFormat format, VkExtent2D size, VkImageUsageFlags usage,
                    FfxApiResourceState state)
{
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {size.width, size.height, 1};
    info.mipLevels = info.arrayLayers = 1;
    info.usage = usage;
    const auto extra = (usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) ? FFX_API_RESOURCE_USAGE_RENDERTARGET : 0;
    return ffxApiGetResourceVK(reinterpret_cast<void*>(image), ffxApiGetImageResourceDescriptionVK(image, info, extra), state);
}

void Transition(VkCommandBuffer cmd, VkImage image, VkImageLayout before, VkImageLayout after,
                VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage,
                VkAccessFlags srcAccess, VkAccessFlags dstAccess)
{
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = srcAccess;
    barrier.dstAccessMask = dstAccess;
    barrier.oldLayout = before;
    barrier.newLayout = after;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}
}

struct NssRaster::State {
    struct Output {
        VulkanImage image;
        bool initialized = false;
    };
    VkExtent2D render{}, output{};
    ffxContext context{};
    ffxCreateBackendVKDesc backend{};
    ffxApiCreateContextDescNss info{};
    RasterDepthInput depth;
    std::array<Output, 2> outputs;
    std::vector<glm::vec2> jitter;
    unsigned index = 0;
    bool reset = true;
    bool loggedFailure = false;
    glm::mat4 previousView{1.0f}, previousProjection{1.0f};
    uint64_t lastFrameSerial = 0;
    std::chrono::steady_clock::time_point lastDispatch{};

    ~State() { if (context) ffxDestroyContext(&context, nullptr); }
};

void SetRasterNssDeviceStatus(const char* unavailableReason, bool emulated, bool fp16Enabled)
{
    s_UnavailableReason = unavailableReason;
    s_Emulated = emulated;
    s_Fp16Enabled = fp16Enabled;
}

const char* GetRasterNssUnavailableReason()
{
    return g_Device ? s_UnavailableReason : "NSS device pending";
}

bool IsRasterNssSupported()
{
    return GetRasterNssUnavailableReason() == nullptr;
}

bool IsRasterNssEmulated() { return IsRasterNssSupported() && s_Emulated; }
bool IsRasterNssFp16Enabled() { return IsRasterNssSupported() && s_Fp16Enabled; }

bool NssRaster::Init(VkExtent2D render)
{
    if (!IsRasterNssSupported() || render.width < 8 || render.height < 8) return false;
    auto state = std::make_unique<State>();
    state->render = render;
    // Exact 2x selects the SDK's static LUT. Tonemapping handles the one-pixel
    // difference if the physical display extent is odd.
    state->output = {render.width * 2, render.height * 2};
    if (!state->depth.Init(render)) return false;
    for (auto& slot : state->outputs) {
        if (!slot.image.Create(state->output.width, state->output.height, kColorFormat, VK_IMAGE_TILING_OPTIMAL,
                               kOutputUsage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ||
            !slot.image.CreateView(kColorFormat, VK_IMAGE_ASPECT_COLOR_BIT)) return false;
    }

    auto& backend = state->backend;
    backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
    backend.vkInstance = g_Instance;
    backend.vkPhysicalDevice = g_PhysicalDevice;
    backend.vkDevice = g_Device;
    backend.vkDeviceProcAddr = vkGetDeviceProcAddr;
    backend.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    auto& info = state->info;
    info.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_NSS;
    info.header.pNext = &backend.header;
    info.flags = FFX_API_NSS_CONTEXT_FLAG_QUANTIZED;
    if (!s_Fp16Enabled) info.flags |= FFX_API_NSS_CONTEXT_FLAG_DISABLE_16BIT;
    info.maxRenderSize = {render.width, render.height};
    info.maxUpscaleSize = {state->output.width, state->output.height};
    info.qualityMode = FFX_API_NSS_SHADER_QUALITY_MODE_BALANCED;
    info.fpMessage = [](uint32_t type, const char* message) {
        if (type <= FFX_API_MESSAGE_TYPE_WARNING) LOGW("[Arm NSS] %s", message);
    };

    const auto created = ffxCreateContext(&state->context, &info.header, nullptr);
    if (created != FFX_API_RETURN_OK) {
        LOGW("[Arm NSS] Context creation failed (%u)", unsigned(created));
        if (s_Emulated) s_UnavailableReason = "NSS ML context creation failed";
        return false;
    }
    int32_t phaseCount = 0;
    ffxApiQueryDescNssGetJitterPhaseCount phases{{FFX_API_QUERY_DESC_TYPE_NSS_GETJITTERPHASECOUNT, nullptr},
                                              render.width, state->output.width, &phaseCount};
    if (ffxQuery(nullptr, &phases.header) != FFX_API_RETURN_OK || phaseCount <= 0) return false;
    state->jitter.resize(static_cast<size_t>(phaseCount));
    for (int32_t index = 0; index < phaseCount; ++index) {
        auto& offset = state->jitter[index];
        ffxApiQueryDescNssGetJitterOffset query{{FFX_API_QUERY_DESC_TYPE_NSS_GETJITTEROFFSET, nullptr},
                                              index, phaseCount, &offset.x, &offset.y};
        if (ffxQuery(nullptr, &query.header) != FFX_API_RETURN_OK) return false;
    }
    LOGI("[Arm NSS] Ready %ux%u -> %ux%u (Balanced, %s)", render.width, render.height,
         state->output.width, state->output.height, s_Fp16Enabled ? "FP16" : "FP32");
    m_State = std::move(state);
    return true;
}

glm::vec2 NssRaster::Jitter(uint32_t index) const
{
    if (!m_State) return {};
    const auto& state = *m_State;
    // Arm returns the sample-position offset, opposite to raster displacement.
    return -2.0f * state.jitter[index % state.jitter.size()] / glm::vec2(state.render.width, state.render.height);
}

void NssRaster::ResetHistory()
{
    if (m_State) m_State->reset = true;
}

NssRaster::Image NssRaster::Record(VkCommandBuffer cmd, const Frame& frame, float exposure)
{
    if (!m_State || !frame.color.image || !frame.depth || !frame.motion.image) return {};
    auto& state = *m_State;
    auto& current = state.outputs[state.index];
    auto& history = state.outputs[1 - state.index];
    state.depth.Record(cmd, frame.depth, "nss.depth");
    if (!history.initialized) {
        const VkImage image = history.image.GetImage();
        Transition(cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
        const VkClearColorValue color{};
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
        Transition(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kRead, VK_PIPELINE_STAGE_TRANSFER_BIT,
                   kReadStages, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
        history.initialized = true;
    }
    const VkImage result = current.image.GetImage();
    Transition(cmd, result, current.initialized ? kRead : VK_IMAGE_LAYOUT_UNDEFINED, kWrite,
               current.initialized ? kReadStages : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, current.initialized ? VK_ACCESS_SHADER_READ_BIT : 0,
               VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);

    ffxApiDispatchDescNss dispatch{};
    dispatch.header.type = FFX_API_DISPATCH_DESC_TYPE_NSS;
    dispatch.commandList = cmd;
    constexpr auto readState = FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ;
    constexpr auto colorUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    dispatch.color = Wrap(frame.color.image, frame.color.format, state.render, colorUsage, readState);
    dispatch.depth = Wrap(state.depth.GetImage(), VK_FORMAT_R32_SFLOAT, state.render,
                          VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT, readState);
    dispatch.motionVectors = Wrap(frame.motion.image, frame.motion.format, state.render, colorUsage, readState);
    dispatch.output = Wrap(result, kColorFormat, state.output, kOutputUsage, FFX_API_RESOURCE_STATE_RENDER_TARGET);
    dispatch.outputTm1 = Wrap(history.image.GetImage(), kColorFormat, state.output, kOutputUsage, readState);
    dispatch.jitterOffset = {-frame.clipJitter.x * float(state.render.width) * 0.5f,
                             -frame.clipJitter.y * float(state.render.height) * 0.5f};
    dispatch.renderSize = {state.render.width, state.render.height};
    dispatch.upscaleSize = {state.output.width, state.output.height};
    dispatch.motionVectorScale = {-float(state.render.width), -float(state.render.height)};
    dispatch.exposure = exposure;
    const auto& projection = frame.projection;
    dispatch.cameraNear = projection[3][2] / projection[2][2];
    dispatch.cameraFar = projection[3][2] / (projection[2][2] + 1.0f);
    dispatch.cameraFovAngleVertical = 2.0f * std::atan(1.0f / std::abs(projection[1][1]));
    const auto now = std::chrono::steady_clock::now();
    const float delta = state.lastFrameSerial ?
        std::chrono::duration<float, std::milli>(now - state.lastDispatch).count() : 16.667f;
    dispatch.frameTimeDelta = std::clamp(delta, 1.0f, 100.0f);
    const auto camera = glm::inverse(frame.view);
    const auto previous = glm::inverse(state.previousView);
    dispatch.reset = state.reset || frame.reset || GetCurrentFrameSerial() != state.lastFrameSerial + 1 ||
                     delta > 1000.0f || projection != state.previousProjection ||
                     glm::distance(glm::vec3(camera[3]), glm::vec3(previous[3])) > 5.0f ||
                     glm::dot(glm::normalize(glm::vec3(camera[2])), glm::normalize(glm::vec3(previous[2]))) < 0.5f;

    const auto error = ffxDispatch(&state.context, &dispatch.header);
    Transition(cmd, result, kWrite, kRead, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
               kReadStages, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    current.initialized = true;
    state.reset = error != FFX_API_RETURN_OK;
    if (state.reset) {
        if (!state.loggedFailure) LOGW("[Arm NSS] Dispatch failed (%u); displaying the current HDR input", unsigned(error));
        state.loggedFailure = true;
        if (IsRasterNssEmulated()) {
            s_UnavailableReason = "NSS ML dispatch failed";
            RequestPostProcessRebuild();
        }
        return {};
    }
    if (state.lastFrameSerial == 0) LOGI("[Arm NSS] First dispatch succeeded");
    state.lastFrameSerial = GetCurrentFrameSerial();
    state.lastDispatch = now;
    state.previousView = frame.view;
    state.previousProjection = projection;
    state.index = 1 - state.index;
    return {result, current.image.GetView(), kColorFormat};
}
#else
struct NssRaster::State {};
void SetRasterNssDeviceStatus(const char*, bool, bool) {}
const char* GetRasterNssUnavailableReason() { return "NSS absent from this build"; }
bool IsRasterNssSupported() { return false; }
bool IsRasterNssEmulated() { return false; }
bool IsRasterNssFp16Enabled() { return false; }
bool NssRaster::Init(VkExtent2D) { return false; }
glm::vec2 NssRaster::Jitter(uint32_t) const { return {}; }
void NssRaster::ResetHistory() {}
NssRaster::Image NssRaster::Record(VkCommandBuffer, const Frame&, float) { return {}; }
#endif

NssRaster::NssRaster() = default;
NssRaster::~NssRaster() = default;

}
