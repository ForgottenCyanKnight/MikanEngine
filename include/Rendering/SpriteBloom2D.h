#pragma once
#include "Platform/Export.h"
#include <vulkan/vulkan.h>
#include <memory>

class Renderer2D;
struct RenderWorld;

// Optional standalone sprite postprocess. No images/pipelines until explicitly
// enabled; world only, before HUD. Resources belong to fenced frame slots.
class MIKAN_API SpriteBloom2D {
public:
    static SpriteBloom2D& GetInstance();
    void SetEnabled(bool enabled);
    bool IsEnabled() const;
    bool IsActive() const;
    // Linear HDR additive mix weight [0,2]; changing it only updates push data.
    void SetIntensity(float intensity);
    float GetIntensity() const;
    bool RecordWorld(VkCommandBuffer cmd, uint32_t width, uint32_t height,
                     Renderer2D& renderer, const RenderWorld& world);
    void Composite(VkCommandBuffer cmd, uint32_t width, uint32_t height);
    void Cleanup();
private:
    SpriteBloom2D();
    ~SpriteBloom2D();
    struct Impl;
    std::unique_ptr<Impl> m_Impl;
};
