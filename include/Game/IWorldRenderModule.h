#pragma once
#include "Platform/Export.h"
#include <vulkan/vulkan.h>
#include <cstdint>

namespace Game {
// Optional rendering capability. Kept separate from IGameModule so existing
// gameplay module vtables remain compatible. Called outside any render pass,
// after the physical frame's fence wait and before the screen-space UI pass.
class MIKAN_API IWorldRenderModule {
public:
    virtual ~IWorldRenderModule() = default;
    virtual void RecordWorldFrame(VkCommandBuffer commandBuffer, uint32_t width, uint32_t height) = 0;
    // Composited before Canvas2D, so authored UI stays above the world image.
    virtual VkDescriptorSet GetWorldFrameTexture() const = 0;
};
}
