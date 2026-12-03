#include "Rendering/UIBackdrop2D.h"
#include "Core/VulkanContext.h"
#include "Core/VulkanManager.h"
#include "Core/Log.h"
#include <array>
#include <limits>

namespace {
constexpr uint32_t kFrameSlots = 3, kViewSlots = 3;
struct BackdropImage {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDescriptorSet descriptor = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0, height = 0;
    bool initialized = false;
    uint64_t lastCaptureSerial = std::numeric_limits<uint64_t>::max();
};
uint32_t DeviceMemoryType(uint32_t bits) {
    VkPhysicalDeviceMemoryProperties properties{};
    vkGetPhysicalDeviceMemoryProperties(g_PhysicalDevice, &properties);
    for (uint32_t i = 0; i < properties.memoryTypeCount; ++i)
        if ((bits & (1u << i)) &&
            (properties.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) return i;
    return UINT32_MAX;
}
VkImageMemoryBarrier ImageBarrier(VkImage image, VkImageLayout from, VkImageLayout to,
                                 VkAccessFlags read, VkAccessFlags write) {
    VkImageMemoryBarrier result{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    result.oldLayout = from; result.newLayout = to;
    result.srcAccessMask = read; result.dstAccessMask = write;
    result.srcQueueFamilyIndex = result.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    result.image = image; result.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return result;
}
}

struct UIBackdrop2D::Impl {
    VkDevice device = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    std::array<std::array<BackdropImage, kViewSlots>, kFrameSlots> images{};

    void ReleaseImage(BackdropImage& image) {
        if (image.descriptor && pool) vkFreeDescriptorSets(device, pool, 1, &image.descriptor);
        if (image.view) vkDestroyImageView(device, image.view, g_Allocator);
        if (image.image) vkDestroyImage(device, image.image, g_Allocator);
        if (image.memory) vkFreeMemory(device, image.memory, g_Allocator);
        image = {};
    }
    bool Initialize(VkDescriptorSetLayout sampledLayout) {
        device = g_Device; layout = sampledLayout;
        VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kFrameSlots * kViewSlots};
        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
        poolInfo.maxSets = size.descriptorCount; poolInfo.poolSizeCount = 1; poolInfo.pPoolSizes = &size;
        if (vkCreateDescriptorPool(device, &poolInfo, g_Allocator, &pool) != VK_SUCCESS) return false;
        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_LINEAR;
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.maxLod = 0; samplerInfo.maxAnisotropy = 1;
        return vkCreateSampler(device, &samplerInfo, g_Allocator, &sampler) == VK_SUCCESS;
    }
    bool CreateImage(BackdropImage& result, VkFormat format, uint32_t width, uint32_t height) {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(g_PhysicalDevice, format, &properties);
        if ((properties.optimalTilingFeatures & (VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
              VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)) !=
            (VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)) return false;
        VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        imageInfo.imageType = VK_IMAGE_TYPE_2D; imageInfo.format = format;
        imageInfo.extent = {width, height, 1}; imageInfo.mipLevels = imageInfo.arrayLayers = 1;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT; imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateImage(device, &imageInfo, g_Allocator, &result.image) != VK_SUCCESS) return false;
        VkMemoryRequirements requirements{};
        vkGetImageMemoryRequirements(device, result.image, &requirements);
        const uint32_t memoryType = DeviceMemoryType(requirements.memoryTypeBits);
        if (memoryType == UINT32_MAX) return false;
        VkMemoryAllocateInfo memoryInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        memoryInfo.allocationSize = requirements.size; memoryInfo.memoryTypeIndex = memoryType;
        if (vkAllocateMemory(device, &memoryInfo, g_Allocator, &result.memory) != VK_SUCCESS ||
            vkBindImageMemory(device, result.image, result.memory, 0) != VK_SUCCESS) return false;
        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        viewInfo.image = result.image; viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D; viewInfo.format = format;
        viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(device, &viewInfo, g_Allocator, &result.view) != VK_SUCCESS) return false;
        VkDescriptorSetAllocateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        setInfo.descriptorPool = pool; setInfo.descriptorSetCount = 1; setInfo.pSetLayouts = &layout;
        if (vkAllocateDescriptorSets(device, &setInfo, &result.descriptor) != VK_SUCCESS) return false;
        VkDescriptorImageInfo binding{sampler, result.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = result.descriptor; write.dstBinding = 0; write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo = &binding;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        result.format = format; result.width = width; result.height = height;
        return true;
    }
};

UIBackdrop2D::UIBackdrop2D() = default;
UIBackdrop2D& UIBackdrop2D::GetInstance() { static UIBackdrop2D instance; return instance; }
UIBackdrop2D::~UIBackdrop2D() = default; // Renderer2D owns the safe GPU teardown point.
void UIBackdrop2D::SetEnabled(bool enabled) { m_Enabled = enabled; if (!enabled) ResetActive(); }

bool UIBackdrop2D::Capture(VkCommandBuffer commandBuffer, VkImage source, VkFormat format,
                         VkImageLayout oldLayout, VkImageLayout restoreLayout,
                         uint32_t width, uint32_t height, uint32_t viewSlot,
                         VkDescriptorSetLayout sampledLayout) {
    ResetActive();
    if (!m_Enabled || !g_Device || !g_PhysicalDevice || !commandBuffer || !source ||
        !sampledLayout || !width || !height || viewSlot >= kViewSlots || format == VK_FORMAT_UNDEFINED) return false;
    if (m_Impl && (m_Impl->device != g_Device || m_Impl->layout != sampledLayout)) {
        // Device/layout recreation must call Cleanup at its existing idle point.
        // Refuse an unsafe implicit destruction while older frames can sample.
        LOGE("[UIBackdrop2D] device or texture layout changed without Cleanup");
        return false;
    }
    if (!m_Impl) {
        m_Impl = std::make_unique<Impl>();
        if (!m_Impl->Initialize(sampledLayout)) { Cleanup(); return false; }
    }
    auto& target = m_Impl->images[GetCurrentFrameIndex() % kFrameSlots][viewSlot];
    const uint64_t serial = GetCurrentFrameSerial();
    if (!target.image || target.width != width || target.height != height || target.format != format) {
        // A second viewport capture in the same command buffer may still use
        // the first descriptor. Never destroy or rewrite it mid-frame.
        if (target.image && target.lastCaptureSerial == serial) return false;
        m_Impl->ReleaseImage(target);
        if (!m_Impl->CreateImage(target, format, width, height)) {
            m_Impl->ReleaseImage(target);
            LOGE("[UIBackdrop2D] cannot create %ux%u sampled capture format=%d", width, height, int(format));
            return false;
        }
    }
    std::array<VkImageMemoryBarrier, 2> before{
        ImageBarrier(source, oldLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
        ImageBarrier(target.image, target.initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, target.initialized ? VK_ACCESS_SHADER_READ_BIT : 0, VK_ACCESS_TRANSFER_WRITE_BIT)
    };
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        0, 0, nullptr, 0, nullptr, uint32_t(before.size()), before.data());
    VkImageCopy copy{};
    copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.extent = {width, height, 1};
    vkCmdCopyImage(commandBuffer, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        target.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    VkAccessFlags restoredAccess = 0;
    if (restoreLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
        restoredAccess = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    else if (restoreLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) restoredAccess = VK_ACCESS_SHADER_READ_BIT;
    std::array<VkImageMemoryBarrier, 2> after{
        ImageBarrier(source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, restoreLayout, VK_ACCESS_TRANSFER_READ_BIT, restoredAccess),
        ImageBarrier(target.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT)
    };
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        0, 0, nullptr, 0, nullptr, uint32_t(after.size()), after.data());
    target.initialized = true; target.lastCaptureSerial = serial;
    m_ActiveDescriptor = target.descriptor;
    return true;
}

void UIBackdrop2D::Cleanup() {
    ResetActive();
    if (!m_Impl) return;
    // If the host already destroyed the device, dropping CPU bookkeeping is
    // safe; calling a remembered VkDevice after teardown is not.
    if (g_Device && m_Impl->device == g_Device) {
        for (auto& frame : m_Impl->images) for (auto& image : frame) m_Impl->ReleaseImage(image);
        if (m_Impl->sampler) vkDestroySampler(g_Device, m_Impl->sampler, g_Allocator);
        if (m_Impl->pool) vkDestroyDescriptorPool(g_Device, m_Impl->pool, g_Allocator);
    }
    m_Impl.reset();
}
