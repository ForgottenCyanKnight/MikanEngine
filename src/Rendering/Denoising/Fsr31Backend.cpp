#include "Fsr31Backend.h"
#include <FidelityFX/host/ffx_fsr3upscaler.h>
#include <FidelityFX/host/backends/vk/ffx_vk.h>
#include <vector>

namespace Rendering {
struct Fsr31Backend::State {
    FfxFsr3UpscalerContext context{};
    std::vector<uint64_t> scratch;
    FfxDimensions2D input{}, output{};
    bool created = false;
    ~State() {
        if (created) ffxFsr3UpscalerContextDestroy(&context);
    }
};

Fsr31Backend::Fsr31Backend() = default;
Fsr31Backend::~Fsr31Backend() = default;

int Fsr31Backend::Init(VkDevice device, VkPhysicalDevice physical, VkExtent2D input, VkExtent2D output) {
    state = std::make_unique<State>();
    VkDeviceContext vk{device, physical, vkGetDeviceProcAddr};
    FfxFsr3UpscalerContextDescription info{};
    info.maxRenderSize = state->input = {input.width, input.height};
    info.maxUpscaleSize = state->output = {output.width, output.height};
    info.flags = FFX_FSR3UPSCALER_ENABLE_HIGH_DYNAMIC_RANGE | FFX_FSR3UPSCALER_ENABLE_AUTO_EXPOSURE;
    const auto bytes = ffxGetScratchMemorySizeVK(physical, 1);
    state->scratch.resize((bytes + 7) / 8);
    auto error = ffxGetInterfaceVK(&info.backendInterface, ffxGetDeviceVK(&vk), state->scratch.data(), bytes, 1);
    if (error != FFX_OK) return error;
    error = ffxFsr3UpscalerContextCreate(&state->context, &info);
    state->created = error == FFX_OK;
    return error;
}

void Fsr31Backend::Jitter(uint32_t index, float& x, float& y) const {
    const int phases = ffxFsr3UpscalerGetJitterPhaseCount(state->input.width, state->output.width);
    ffxFsr3UpscalerGetJitterOffset(&x, &y, int(index % uint32_t(std::max(phases, 1))), phases);
}

int Fsr31Backend::Record(const Dispatch& f) {
    auto texture = [](VkImage image, FfxDimensions2D size, FfxSurfaceFormat format, bool write = false) {
        FfxResourceDescription desc{FFX_RESOURCE_TYPE_TEXTURE2D, format, size.width, size.height, 1, 1,
                                    FFX_RESOURCE_FLAGS_NONE, write ? FFX_RESOURCE_USAGE_UAV : FFX_RESOURCE_USAGE_READ_ONLY};
        return ffxGetResourceVK(reinterpret_cast<void*>(image), desc, nullptr,
                                write ? FFX_RESOURCE_STATE_UNORDERED_ACCESS : FFX_RESOURCE_STATE_COMPUTE_READ);
    };
    FfxFsr3UpscalerDispatchDescription d{};
    d.commandList = ffxGetCommandListVK(f.cmd);
    d.renderSize = state->input;
    d.upscaleSize = state->output;
    d.color = texture(f.color, d.renderSize, ffxGetSurfaceFormatVK(f.colorFormat));
    d.depth = texture(f.depth, d.renderSize, FFX_SURFACE_FORMAT_R32_FLOAT);
    d.motionVectors = texture(f.motion, d.renderSize, FFX_SURFACE_FORMAT_R16G16_FLOAT);
    d.dilatedDepth = texture(f.dilatedDepth, d.renderSize, FFX_SURFACE_FORMAT_R32_FLOAT, true);
    d.dilatedMotionVectors = texture(f.dilatedMotion, d.renderSize, FFX_SURFACE_FORMAT_R16G16_FLOAT, true);
    d.reconstructedPrevNearestDepth = texture(f.reconstructedDepth, d.renderSize, FFX_SURFACE_FORMAT_R32_UINT, true);
    d.output = texture(f.result, d.upscaleSize, FFX_SURFACE_FORMAT_R16G16B16A16_FLOAT, true);
    d.motionVectorScale = {-float(d.renderSize.width), -float(d.renderSize.height)};
    d.jitterOffset = {f.jitterX, f.jitterY};
    d.frameTimeDelta = f.deltaMs;
    d.cameraNear = f.nearPlane;
    d.cameraFar = f.farPlane;
    d.cameraFovAngleVertical = f.fovY;
    d.preExposure = d.viewSpaceToMetersFactor = 1.0f;
    d.reset = f.reset;
    d.enableSharpening = f.sharpen;
    d.sharpness = f.sharpness;
    return ffxFsr3UpscalerContextDispatch(&state->context, &d);
}
}

#include <FidelityFX/host/ffx_frameinterpolation.h>
#include <FidelityFX/host/ffx_opticalflow.h>

namespace Rendering {
struct Fsr31Generator::State {
    FfxOpticalflowContext flow{};
    FfxFrameInterpolationContext interpolation{};
    FfxDimensions2D render{}, display{};
    std::vector<uint64_t> ofScratch, fiScratch;
    bool hasFlow=false, hasInterpolation=false;
    ~State() {
        if (hasInterpolation) ffxFrameInterpolationContextDestroy(&interpolation);
        if (hasFlow) ffxOpticalflowContextDestroy(&flow);
    }
};

Fsr31Generator::Fsr31Generator() = default;
Fsr31Generator::~Fsr31Generator() = default;

int Fsr31Generator::Init(VkDevice device, VkPhysicalDevice physical, VkExtent2D render, VkExtent2D display) {
    state = std::make_unique<State>();
    VkDeviceContext vk{device, physical, vkGetDeviceProcAddr};
    auto setup = [&](FfxInterface& backend, std::vector<uint64_t>& scratch) {
        auto bytes = ffxGetScratchMemorySizeVK(physical, 1);
        scratch.resize((bytes + 7) / 8);
        return ffxGetInterfaceVK(&backend, ffxGetDeviceVK(&vk), scratch.data(), bytes, 1);
    };
    FfxOpticalflowContextDescription of{};
    of.resolution = state->display = {display.width, display.height};
    if (int e=setup(of.backendInterface,state->ofScratch)) return e;
    if (int e=ffxOpticalflowContextCreate(&state->flow,&of)) return e;
    state->hasFlow=true;
    FfxFrameInterpolationContextDescription fi{};
    fi.maxRenderSize = state->render = {render.width,render.height};
    fi.displaySize = state->display;
    fi.flags = FFX_FRAMEINTERPOLATION_ENABLE_HDR_COLOR_INPUT;
    fi.backBufferFormat = fi.previousInterpolationSourceFormat = FFX_SURFACE_FORMAT_R16G16B16A16_FLOAT;
    if (int e=setup(fi.backendInterface,state->fiScratch)) return e;
    if (int e=ffxFrameInterpolationContextCreate(&state->interpolation,&fi)) return e;
    state->hasInterpolation=true;
    return 0;
}

int Fsr31Generator::Record(const Fsr31Backend::Dispatch& f, const Images& images, uint64_t serial) {
    auto resource=[](VkImage image,FfxDimensions2D size,FfxSurfaceFormat format,bool uav=true) {
        FfxResourceDescription desc{FFX_RESOURCE_TYPE_TEXTURE2D,format,size.width,size.height,1,1,
            FFX_RESOURCE_FLAGS_NONE,uav ? FFX_RESOURCE_USAGE_UAV : FFX_RESOURCE_USAGE_READ_ONLY};
        return ffxGetResourceVK(image,desc,nullptr,uav ? FFX_RESOURCE_STATE_UNORDERED_ACCESS : FFX_RESOURCE_STATE_COMPUTE_READ);
    };
    const auto render=state->render, display=state->display;
    FfxFrameInterpolationPrepareDescription p{};
    p.commandList=ffxGetCommandListVK(f.cmd);
    p.renderSize=render;
    p.jitterOffset={f.jitterX,f.jitterY};
    p.motionVectorScale={-float(render.width),-float(render.height)};
    p.frameTimeDelta=f.deltaMs;
    p.cameraNear=f.nearPlane;
    p.cameraFar=f.farPlane;
    p.cameraFovAngleVertical=f.fovY;
    p.viewSpaceToMetersFactor=1.f;
    p.depth=resource(f.depth,render,FFX_SURFACE_FORMAT_R32_FLOAT,false);
    p.motionVectors=resource(f.motion,render,FFX_SURFACE_FORMAT_R16G16_FLOAT,false);
    p.frameID=serial;
    p.dilatedDepth=resource(images.depth,render,FFX_SURFACE_FORMAT_R32_FLOAT);
    p.dilatedMotionVectors=resource(images.motion,render,FFX_SURFACE_FORMAT_R16G16_FLOAT);
    p.reconstructedPrevDepth=resource(images.previousDepth,render,FFX_SURFACE_FORMAT_R32_UINT);
    if (int e=ffxFrameInterpolationPrepare(&state->interpolation,&p)) return e;

    // The upstream optical-flow field stores displacements in output pixels.
    const FfxDimensions2D blocks{(display.width+7)/8,(display.height+7)/8};
    FfxOpticalflowDispatchDescription of{};
    of.commandList=p.commandList;
    of.color=resource(f.result,display,FFX_SURFACE_FORMAT_R16G16B16A16_FLOAT,false);
    of.opticalFlowVector=resource(images.flow,blocks,FFX_SURFACE_FORMAT_R16G16_SINT);
    of.opticalFlowSCD=resource(images.sceneChange,{3,1},FFX_SURFACE_FORMAT_R32_UINT);
    of.reset=f.reset;
    of.backbufferTransferFunction=FFX_BACKBUFFER_TRANSFER_FUNCTION_SCRGB;
    of.minMaxLuminance={0.f,80.f};
    if (int e=ffxOpticalflowContextDispatch(&state->flow,&of)) return e;

    FfxFrameInterpolationDispatchDescription d{};
    d.commandList=p.commandList;
    d.displaySize=display;
    d.renderSize=render;
    d.currentBackBuffer=of.color;
    d.output=resource(images.output,display,FFX_SURFACE_FORMAT_R16G16B16A16_FLOAT);
    d.interpolationRect={0,0,int32_t(display.width),int32_t(display.height)};
    d.opticalFlowVector=of.opticalFlowVector;
    d.opticalFlowSceneChangeDetection=of.opticalFlowSCD;
    d.opticalFlowBufferSize=blocks;
    d.opticalFlowScale={1.f/display.width,1.f/display.height};
    d.opticalFlowBlockSize=8;
    d.cameraNear=p.cameraNear;
    d.cameraFar=p.cameraFar;
    d.cameraFovAngleVertical=p.cameraFovAngleVertical;
    d.viewSpaceToMetersFactor=1.f;
    d.frameTimeDelta=f.deltaMs;
    d.reset=f.reset;
    d.backBufferTransferFunction=FFX_BACKBUFFER_TRANSFER_FUNCTION_SCRGB;
    d.minMaxLuminance[1]=80.f;
    d.frameID=serial;
    d.dilatedDepth=p.dilatedDepth;
    d.dilatedMotionVectors=p.dilatedMotionVectors;
    d.reconstructedPrevDepth=p.reconstructedPrevDepth;
    return ffxFrameInterpolationDispatch(&state->interpolation,&d);
}
}
