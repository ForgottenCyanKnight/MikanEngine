#pragma once

#include "Rendering/Denoising/Fsr2Raster.h"

namespace Rendering {

MIKAN_API bool IsRasterNssSupported();
MIKAN_API bool IsRasterNssEmulated();
MIKAN_API bool IsRasterNssFp16Enabled();
MIKAN_API const char* GetRasterNssUnavailableReason();
// Reasons are string literals owned by device setup. Null marks a ready device.
void SetRasterNssDeviceStatus(const char* unavailableReason, bool emulated, bool fp16Enabled);

class NssRaster {
public:
    using Image = Fsr2Raster::Image;
    using Frame = Fsr2Raster::Frame;

    NssRaster();
    ~NssRaster();
    bool Init(VkExtent2D render, VkExtent2D output);
    glm::vec2 Jitter(uint32_t index) const;
    void ResetHistory();
    Image Record(VkCommandBuffer cmd, const Frame& frame, float exposure);

private:
    struct State;
    std::unique_ptr<State> m_State;
};

}
