#pragma once
#include <memory>
#include <vulkan/vulkan.h>

namespace Rendering {
// ABI boundary between the two incompatible FidelityFX SDKs. No Ffx types
// leave this translation unit. All images are owned by the engine.
class Fsr31Backend {
public:
    struct Dispatch {
        VkCommandBuffer cmd;
        VkImage color, depth, motion, result;
        VkFormat colorFormat;
        VkImage dilatedDepth, dilatedMotion, reconstructedDepth;
        float jitterX, jitterY, deltaMs, nearPlane, farPlane, fovY, sharpness;
        bool reset, sharpen;
    };
    Fsr31Backend();
    ~Fsr31Backend();
    int Init(VkDevice device, VkPhysicalDevice physical, VkExtent2D input, VkExtent2D output);
    void Jitter(uint32_t index, float& x, float& y) const;
    int Record(const Dispatch& frame);
private:
    struct State;
    std::unique_ptr<State> state;
};
}

namespace Rendering {
// Standalone FSR 3.1 frame generation. All shared images are owned by the caller.
class Fsr31Generator {
public:
    struct Images {
        VkImage depth, motion, previousDepth, flow, sceneChange, output;
    };
    Fsr31Generator();
    ~Fsr31Generator();
    int Init(VkDevice, VkPhysicalDevice, VkExtent2D render, VkExtent2D display);
    int Record(const Fsr31Backend::Dispatch&, const Images&, uint64_t serial);
private:
    struct State;
    std::unique_ptr<State> state;
};
}
