#pragma once
#include "Platform/Export.h"
#include <vulkan/vulkan.h>
#include <memory>
#include <glm/glm.hpp>
class Renderer2D;
// Opt-in low-resolution sprite capture for pixel-art cameras, reflection
// sources and portals. Images belong to fenced swapchain slots. No allocations
// until Begin; scene and HUD can be recorded separately.
class MIKAN_API SpriteCapture2D {
public:
    SpriteCapture2D();
    ~SpriteCapture2D();
    SpriteCapture2D(const SpriteCapture2D&)=delete;
    SpriteCapture2D& operator=(const SpriteCapture2D&)=delete;
    bool Begin(VkCommandBuffer cmd,Renderer2D& renderer,uint32_t width,uint32_t height,
               const glm::mat4& viewProjection,glm::vec4 clear=glm::vec4(0));
    // Explicit bitmap material mask: bit 0 = alpha, bit 2 = additive. Ordinary
    // Begin keeps requesting only bit 0 and retains its existing ABI.
    bool BeginWithMaterials(VkCommandBuffer cmd,Renderer2D& renderer,uint32_t width,uint32_t height,
               const glm::mat4& viewProjection,uint32_t shaderModes,glm::vec4 clear=glm::vec4(0));
    void End(VkCommandBuffer cmd,Renderer2D& renderer);
    VkImageView GetView()const;
    VkRenderPass GetRenderPass()const;
    void Cleanup();
private:
    struct Impl;std::unique_ptr<Impl> impl;
};
