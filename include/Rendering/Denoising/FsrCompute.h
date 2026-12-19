#pragma once
#include "Rendering/Denoising/Fsr2Raster.h"

namespace Rendering {
// Shared SDK dispatch for HDR inputs in shader-read layout. Device depth
// is an R32F color image in Vulkan's [0,1] range, not linear distance.
class FsrCompute {
public:
    enum class Version { Fsr2, Fsr31 };
    static const char* UnavailableReason(Version version);
    using Image = Fsr2Raster::Image;
    using Frame = Fsr2Raster::Frame;
    FsrCompute();
    ~FsrCompute();
    bool Init(VkExtent2D render, VkExtent2D output, Version version = Version::Fsr2);
    glm::vec2 Jitter(uint32_t index) const;
    void ResetHistory();
    struct Generated {
        Image image{};
        const char* issue=nullptr;
    };
    Image Record(VkCommandBuffer cmd, const Frame& frame, VkImage deviceDepth, float cameraCutDistance = 5.0f, Generated* midpoint = nullptr);
private:
    struct State;
    std::unique_ptr<State> m_State;
};
}
