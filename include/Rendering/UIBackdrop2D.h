#pragma once
#include "Platform/Export.h"
#include <vulkan/vulkan.h>
#include <cstdint>
#include <memory>

// Optional copy of the completed scene, made before any Canvas/UI draw. Glass
// controls sample this separate image instead of reading their active render
// attachment or previously composited UI. All calls run on the render thread.
class MIKAN_API UIBackdrop2D final {
public:
    static UIBackdrop2D& GetInstance();
    void SetEnabled(bool enabled);
    bool IsEnabled() const { return m_Enabled; }
    // Called outside a render pass after this frame slot's fence has retired.
    // viewSlot: 0=SceneView, 1=GameView, 2=swapchain. sampledLayout is the
    // Renderer2D one-combined-image-sampler texture layout. Source must have
    // TRANSFER_SRC usage. Returns false with no active descriptor on failure.
    bool Capture(VkCommandBuffer commandBuffer, VkImage source, VkFormat format,
                 VkImageLayout oldLayout, VkImageLayout restoreLayout,
                 uint32_t width, uint32_t height, uint32_t viewSlot,
                 VkDescriptorSetLayout sampledLayout);
    VkDescriptorSet GetDescriptor() const { return m_ActiveDescriptor; }
    void ResetActive() { m_ActiveDescriptor = VK_NULL_HANDLE; }
    // Fence/device-idle teardown only, before Renderer2D's texture layout dies.
    // Disabling the feature does not destroy potentially in-flight resources.
    void Cleanup();
    ~UIBackdrop2D();
private:
    UIBackdrop2D() = default;
    UIBackdrop2D(const UIBackdrop2D&) = delete;
    UIBackdrop2D& operator=(const UIBackdrop2D&) = delete;
    struct Impl;
    std::unique_ptr<Impl> m_Impl;
    bool m_Enabled = false;
    VkDescriptorSet m_ActiveDescriptor = VK_NULL_HANDLE;
};
