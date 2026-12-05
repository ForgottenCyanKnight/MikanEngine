#pragma once

#include "Core/EngineConfig.h"
#include "Core/EngineGlobal.h"
#include "Core/VulkanGpuProfiler.h"
#include "Rendering/RendererBase.h"

#include <algorithm>
#include <vector>

namespace Rendering {

// Adapt any sampled depth attachment to an SDK-owned descriptor using R32F.
// This avoids requiring a particular depth/stencil format from the driver.
class RasterDepthInput {
public:
    ~RasterDepthInput()
    {
        if (m_Pipeline) vkDestroyPipeline(g_Device, m_Pipeline, g_Allocator);
        if (m_Layout) vkDestroyPipelineLayout(g_Device, m_Layout, g_Allocator);
        if (m_Sampler) vkDestroySampler(g_Device, m_Sampler, g_Allocator);
    }

    bool Init(VkExtent2D size)
    {
        m_Size = size;
        if (!m_Depth.Create(size.width, size.height, VK_FORMAT_R32_SFLOAT, VK_IMAGE_TILING_OPTIMAL,
                            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ||
            !m_Depth.CreateView(VK_FORMAT_R32_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT)) return false;

        m_Descriptors.AddBinding(0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_COMPUTE_BIT);
        m_Descriptors.AddBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT);
        const auto slots = std::max(1u, g_MainWindowData.ImageCount);
        if (!m_Descriptors.CreateLayout() || !m_Descriptors.CreatePool(slots)) return false;
        m_Sets.resize(slots);
        for (auto& set : m_Sets)
            if (!m_Descriptors.AllocateSet(set)) return false;

        VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sampler.magFilter = sampler.minFilter = VK_FILTER_NEAREST;
        sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(g_Device, &sampler, g_Allocator, &m_Sampler) != VK_SUCCESS) return false;

        const auto binding = m_Descriptors.GetLayout();
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount = 1;
        layout.pSetLayouts = &binding;
        if (vkCreatePipelineLayout(g_Device, &layout, g_Allocator, &m_Layout) != VK_SUCCESS) return false;

        const auto shader = RendererUtils::ReadFile(EngineConfig::GetShaderPath("fsr2_raster_depth.comp.spv"));
        const auto module = RendererUtils::CreateShaderModule(shader, "Raster upscaler depth");
        if (!module) return false;
        VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pipeline.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
                          VK_SHADER_STAGE_COMPUTE_BIT, module, "main", nullptr};
        pipeline.layout = m_Layout;
        const auto result = vkCreateComputePipelines(g_Device, VK_NULL_HANDLE, 1, &pipeline, g_Allocator, &m_Pipeline);
        vkDestroyShaderModule(g_Device, module, g_Allocator);
        return result == VK_SUCCESS;
    }

    void Record(VkCommandBuffer cmd, VkImageView source, const char* timer)
    {
        constexpr auto readLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        constexpr auto readStages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask = m_FrameIndex ? VK_ACCESS_SHADER_READ_BIT : 0;
        barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.oldLayout = m_FrameIndex ? readLayout : VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = m_Depth.GetImage();
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkMemoryBarrier sourceReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        sourceReady.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        sourceReady.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, readStages, 0,
                             1, &sourceReady, 0, nullptr, 1, &barrier);

        const auto set = m_Sets[m_FrameIndex++ % m_Sets.size()];
        const VkDescriptorImageInfo images[] = {
            {m_Sampler, source, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
            {VK_NULL_HANDLE, m_Depth.GetView(), VK_IMAGE_LAYOUT_GENERAL}
        };
        VkWriteDescriptorSet writes[2]{};
        for (uint32_t slot = 0; slot < 2; ++slot) {
            writes[slot] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[slot].dstSet = set;
            writes[slot].dstBinding = slot;
            writes[slot].descriptorCount = 1;
            writes[slot].descriptorType = slot == 0 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            writes[slot].pImageInfo = &images[slot];
        }
        vkUpdateDescriptorSets(g_Device, 2, writes, 0, nullptr);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_Pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_Layout, 0, 1, &set, 0, nullptr);
        {
            Core::VulkanGpuScope timing(cmd, timer);
            vkCmdDispatch(cmd, (m_Size.width + 7) / 8, (m_Size.height + 7) / 8, 1);
        }
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        barrier.newLayout = readLayout;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, readStages,
                             0, 0, nullptr, 0, nullptr, 1, &barrier);
    }

    VkImage GetImage() const { return m_Depth.GetImage(); }
    VkImageView GetView() const { return m_Depth.GetView(); }

private:
    VkExtent2D m_Size{};
    VulkanImage m_Depth;
    VulkanDescriptor m_Descriptors;
    std::vector<VkDescriptorSet> m_Sets;
    size_t m_FrameIndex = 0;
    VkSampler m_Sampler = VK_NULL_HANDLE;
    VkPipelineLayout m_Layout = VK_NULL_HANDLE;
    VkPipeline m_Pipeline = VK_NULL_HANDLE;
};

}
