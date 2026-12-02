#include "Rendering/GpuPowderSimulation.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace Rendering {
GpuPowderSimulation::~GpuPowderSimulation() { Cleanup(); }
void GpuPowderSimulation::SetEnvironment(const Environment& value) {
    m_environment = value;
    auto finite = [](float x, float limit) { return std::isfinite(x) ? std::clamp(x, -limit, limit) : 0.f; };
    m_environment.windX = finite(value.windX, 8); m_environment.windY = finite(value.windY, 8);
    m_environment.x = finite(value.x, 4096); m_environment.y = finite(value.y, 4096);
    m_environment.directionX = finite(value.directionX, 1); m_environment.directionY = finite(value.directionY, 1);
    m_environment.radius = std::clamp(finite(value.radius, 512), 8.f, 512.f);
    m_environment.strength = std::clamp(finite(value.strength, 12), 0.f, 12.f);
    if (uint32_t(value.force) > uint32_t(Force::Repel)) m_environment.force = Force::None;
    m_environment.interpolation = std::clamp(finite(value.interpolation, 1), 0.f, 1.f);
}
void GpuPowderSimulation::Require(VkResult r, const char* operation) {
    if (r != VK_SUCCESS) throw std::runtime_error(std::string(operation) + ": VkResult " + std::to_string(r));
}
uint32_t GpuPowderSimulation::MemoryType(uint32_t mask, VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties properties;
    vkGetPhysicalDeviceMemoryProperties(m_physical, &properties);
    for (uint32_t i = 0; i < properties.memoryTypeCount; ++i)
        if ((mask & (1u << i)) && (properties.memoryTypes[i].propertyFlags & flags) == flags) return i;
    throw std::runtime_error("Powder: required memory type unavailable");
}
void GpuPowderSimulation::Buffer(VkDeviceSize bytes, VkBufferUsageFlags usage,
        VkMemoryPropertyFlags flags, VkBuffer& buffer, VkDeviceMemory& memory) {
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = bytes; info.usage = usage; info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    Require(vkCreateBuffer(m_device, &info, nullptr, &buffer), "create powder buffer");
    VkMemoryRequirements req; vkGetBufferMemoryRequirements(m_device, buffer, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size; alloc.memoryTypeIndex = MemoryType(req.memoryTypeBits, flags);
    Require(vkAllocateMemory(m_device, &alloc, nullptr, &memory), "allocate powder buffer");
    Require(vkBindBufferMemory(m_device, buffer, memory, 0), "bind powder buffer");
    m_statistics.allocatedBytes += req.size;
}
bool GpuPowderSimulation::Init(VkPhysicalDevice physical, VkDevice device, uint32_t family,
        const Config& config, const Shaders& shaders, VkDescriptorSetLayout textureLayout) {
    Cleanup(); m_error.clear(); m_device = device; m_physical = physical; m_config = config;
    try {
        if (!physical || !device) throw std::runtime_error("Powder: missing Vulkan device");
        VkPhysicalDeviceProperties props; vkGetPhysicalDeviceProperties(physical, &props);
        const auto& limits = props.limits;
        if (config.width < 32 || config.height < 32 || (config.width & 1) || (config.height & 1)
            || config.width > 4096 || config.height > 4096 || !config.frameSlots || config.frameSlots > 16
            || config.width > limits.maxImageDimension2D || config.height > limits.maxImageDimension2D
            || GetCellBytes() * 2 > limits.maxStorageBufferRange)
            throw std::runtime_error("Powder: invalid or unsupported grid/frame slot size");
        uint32_t count = 0; vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
        std::vector<VkQueueFamilyProperties> queues(count);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, queues.data());
        if (family >= count || !(queues[family].queueFlags & VK_QUEUE_COMPUTE_BIT))
            throw std::runtime_error("Powder requires a compute-capable graphics queue");
        VkFormatProperties format; vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_R8G8B8A8_UNORM, &format);
        const VkFormatFeatureFlags required = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        if ((format.optimalTilingFeatures & required) != required)
            throw std::runtime_error("Powder: RGBA8 storage/sampled image unsupported");
        // Some Vulkan 1.0 devices only permit TOP/BOTTOM timestamps. Our
        // separated compute timings require the finer stage support.
        m_timestampBits = limits.timestampComputeAndGraphics ? queues[family].timestampValidBits : 0;
        m_timestampPeriod = limits.timestampPeriod;
        m_statistics.timestampsSupported = m_timestampBits > 0;
        Buffer(GetCellBytes(), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
               VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, m_cells, m_cellMemory);
        Buffer(GetCellBytes() * 2, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
               VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, m_snapshot, m_snapshotMemory);
        Buffer(GetFieldHalfBytes() * 2, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
               VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, m_field, m_fieldMemory);
        VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        image.imageType = VK_IMAGE_TYPE_2D; image.format = VK_FORMAT_R8G8B8A8_UNORM;
        image.extent = {config.width, config.height, 1}; image.mipLevels = image.arrayLayers = 1;
        image.samples = VK_SAMPLE_COUNT_1_BIT; image.tiling = VK_IMAGE_TILING_OPTIMAL;
        image.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        Require(vkCreateImage(device, &image, nullptr, &m_image), "create powder image");
        VkMemoryRequirements req; vkGetImageMemoryRequirements(device, m_image, &req);
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize = req.size; alloc.memoryTypeIndex = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        Require(vkAllocateMemory(device, &alloc, nullptr, &m_imageMemory), "allocate powder image");
        Require(vkBindImageMemory(device, m_image, m_imageMemory, 0), "bind powder image");
        m_statistics.allocatedBytes += req.size;
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = m_image; view.viewType = VK_IMAGE_VIEW_TYPE_2D; view.format = image.format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        Require(vkCreateImageView(device, &view, nullptr, &m_view), "create powder view");
        std::array<VkDescriptorSetLayoutBinding, 5> bindings{};
        for (uint32_t i = 0; i < bindings.size(); ++i) {
            bindings[i].binding = i; bindings[i].descriptorCount = 1;
            bindings[i].descriptorType = i == 1 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        set.bindingCount = uint32_t(bindings.size()); set.pBindings = bindings.data();
        Require(vkCreateDescriptorSetLayout(device, &set, nullptr, &m_setLayout), "create powder set layout");
        VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)};
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount = 1; layout.pSetLayouts = &m_setLayout;
        layout.pushConstantRangeCount = 1; layout.pPushConstantRanges = &push;
        Require(vkCreatePipelineLayout(device, &layout, nullptr, &m_layout), "create powder pipeline layout");
        for (size_t i = 0; i < shaders.size(); ++i) {
            if (shaders[i].size() < 5 || shaders[i][0] != 0x07230203)
                throw std::runtime_error("Powder: invalid SPIR-V");
            VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            moduleInfo.codeSize = shaders[i].size() * 4; moduleInfo.pCode = shaders[i].data();
            VkShaderModule module = VK_NULL_HANDLE;
            Require(vkCreateShaderModule(device, &moduleInfo, nullptr, &module), "create powder shader");
            VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            pipeline.layout = m_layout; pipeline.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            pipeline.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; pipeline.stage.module = module; pipeline.stage.pName = "main";
            auto result = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &m_pipeline[i]);
            vkDestroyShaderModule(device, module, nullptr); Require(result, "create powder pipeline");
        }
        VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, config.frameSlots * 4},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, config.frameSlots}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}};
        VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool.maxSets = config.frameSlots + 1; pool.poolSizeCount = 3; pool.pPoolSizes = sizes;
        Require(vkCreateDescriptorPool(device, &pool, nullptr, &m_pool), "create powder descriptors");
        std::vector<VkDescriptorSetLayout> layouts(config.frameSlots, m_setLayout);
        m_sets.resize(config.frameSlots); m_slots.resize(config.frameSlots);
        VkDescriptorSetAllocateInfo sets{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        sets.descriptorPool = m_pool; sets.descriptorSetCount = config.frameSlots; sets.pSetLayouts = layouts.data();
        Require(vkAllocateDescriptorSets(device, &sets, m_sets.data()), "allocate powder sets");
        for (uint32_t i = 0; i < config.frameSlots; ++i) {
            auto& slot = m_slots[i];
            Buffer(4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, slot.counters, slot.memory);
            Require(vkMapMemory(device, slot.memory, 0, 4, 0, &slot.mapped), "map powder counter");
            VkDescriptorBufferInfo cells{m_cells, 0, GetCellBytes()}, stats{slot.counters, 0, 4};
            VkDescriptorBufferInfo fields{m_field, 0, GetFieldHalfBytes() * 2}, snapshot{m_snapshot, 0, GetCellBytes() * 2};
            VkDescriptorImageInfo target{VK_NULL_HANDLE, m_view, VK_IMAGE_LAYOUT_GENERAL};
            std::array<VkWriteDescriptorSet, 5> writes{};
            for (uint32_t b = 0; b < writes.size(); ++b) {
                writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; writes[b].dstSet = m_sets[i];
                writes[b].dstBinding = b; writes[b].descriptorCount = 1; writes[b].descriptorType = bindings[b].descriptorType;
            }
            writes[0].pBufferInfo = &cells; writes[1].pImageInfo = &target; writes[2].pBufferInfo = &stats;
            writes[3].pBufferInfo = &fields; writes[4].pBufferInfo = &snapshot;
            vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);
        }
        if (textureLayout) {
            VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            // Fractional downscaling of a dense grid must not select alternating
            // rows/columns. Linear filtering is visual only; simulation cells
            // and the edit brush retain their exact integer coordinates.
            const bool linear = (format.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
            sampler.magFilter = VK_FILTER_NEAREST;
            sampler.minFilter = linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
            sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            Require(vkCreateSampler(device, &sampler, nullptr, &m_sampler), "create powder sampler");
            sets.descriptorSetCount = 1; sets.pSetLayouts = &textureLayout;
            Require(vkAllocateDescriptorSets(device, &sets, &m_texture), "allocate powder texture");
            VkDescriptorImageInfo tex{m_sampler, m_view, VK_IMAGE_LAYOUT_GENERAL};
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = m_texture; write.descriptorCount = 1; write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.pImageInfo = &tex; vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        }
        if (m_timestampBits) {
            VkQueryPoolCreateInfo queries{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            queries.queryType = VK_QUERY_TYPE_TIMESTAMP; queries.queryCount = config.frameSlots * 3;
            Require(vkCreateQueryPool(device, &queries, nullptr, &m_queries), "create powder timers");
        }
        m_tick = m_fieldRead = 0; m_initialized = false; return true;
    } catch (const std::exception& error) {
        m_error = error.what(); Cleanup(); return false;
    }
}

void GpuPowderSimulation::Record(VkCommandBuffer cmd, uint32_t frame, uint32_t steps,
        const std::vector<Brush>& brushes, Reset reset) {
    if (!IsReady() || frame >= m_slots.size() || !cmd) return;
    auto& slot = m_slots[frame];
    if (slot.submitted) {
        std::memcpy(&m_statistics.activeCells, slot.mapped, 4);
        if (m_queries) {
            uint64_t data[3]{};
            if (vkGetQueryPoolResults(m_device, m_queries, frame * 3, 3, sizeof(data), data, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
                const uint64_t mask = m_timestampBits == 64 ? ~uint64_t(0) : (uint64_t(1) << m_timestampBits) - 1;
                m_statistics.simulationMs = double((data[1] - data[0]) & mask) * m_timestampPeriod / 1e6;
                m_statistics.colorMs = double((data[2] - data[1]) & mask) * m_timestampPeriod / 1e6;
                m_statistics.timingAvailable = true;
            }
        }
    }
    m_statistics.dispatches = 0; m_statistics.droppedBrushes = 0;
    if (m_initialized && !steps && brushes.empty() && reset == Reset::None && m_lastShowFlow == m_environment.showFlow
        && (!m_snapshotReady || m_lastInterpolation == m_environment.interpolation)) {
        // Pause/high-refresh frames can sample the existing image directly.
        // Avoid scanning/recoloring millions of unchanged cells.
        m_statistics.simulationMs = m_statistics.colorMs = 0;
        return;
    }
    // Shared grid/image, ordered on one queue. Include the previous UI sampler
    // reads: compute must not overwrite an image still being sampled last frame.
    VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    memory.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &memory, 0, nullptr, 0, nullptr);
    if (!m_initialized) {
        VkImageMemoryBarrier image{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        image.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; image.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        image.srcQueueFamilyIndex = image.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        image.image = m_image; image.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        image.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0, 0, nullptr, 0, nullptr, 1, &image);
        if (reset == Reset::None) reset = Reset::Landscape;
    }
    if (m_queries) {
        vkCmdResetQueryPool(cmd, m_queries, frame * 3, 3);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, m_queries, frame * 3);
    }
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 0, 1, &m_sets[frame], 0, nullptr);
    Push p{}; p.width = m_config.width; p.height = m_config.height; p.tick = m_tick; p.seed = 0x51f15e5u;
    p.fieldWidth = GetFieldWidth(); p.fieldHeight = GetFieldHeight(); p.fieldRead = m_fieldRead;
    p.forceMode = uint32_t(m_environment.force); p.windX = m_environment.windX; p.windY = m_environment.windY;
    p.forceX = m_environment.x; p.forceY = m_environment.y;
    p.forceDX = m_environment.directionX; p.forceDY = m_environment.directionY;
    p.forceRadius = m_environment.radius; p.forceStrength = m_environment.strength;
    p.showFlow = m_environment.showFlow; p.dt = std::min(steps, 16u) / 480.f;
    p.interpolation = m_environment.interpolation;
    auto dispatch = [&](uint32_t pipeline, uint32_t w, uint32_t h) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline[pipeline]);
        vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(p), &p);
        if (pipeline == 3) vkCmdDispatch(cmd, (w + 63) / 64, 1, 1);
        else vkCmdDispatch(cmd, (w + 7) / 8, (h + 7) / 8, 1);
        ++m_statistics.dispatches;
    };
    auto computeBarrier = [&]() {
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0, 1, &barrier, 0, nullptr, 0, nullptr);
    };
    if (reset != Reset::None) {
        p.mode = uint32_t(reset); p.extentX = p.width; p.extentY = p.height;
        dispatch(0, p.width, p.height); computeBarrier(); m_tick = p.tick = 0;
    }
    uint32_t accepted = 0;
    for (const auto& brush : brushes) {
        if (++accepted > 32) { ++m_statistics.droppedBrushes; continue; }
        if (!std::isfinite(brush.fromX) || !std::isfinite(brush.fromY) || !std::isfinite(brush.toX)
            || !std::isfinite(brush.toY) || !std::isfinite(brush.radius) || brush.material >= MaterialCount) continue;
        p.mode = 0; p.material = brush.material;
        p.ax = std::clamp(brush.fromX, 0.f, float(p.width)); p.ay = std::clamp(brush.fromY, 0.f, float(p.height));
        p.bx = std::clamp(brush.toX, 0.f, float(p.width)); p.by = std::clamp(brush.toY, 0.f, float(p.height));
        p.radius = std::clamp(brush.radius, 1.f, 96.f);
        p.offsetX = uint32_t(std::max(0.f, std::floor(std::min(p.ax, p.bx) - p.radius)));
        p.offsetY = uint32_t(std::max(0.f, std::floor(std::min(p.ay, p.by) - p.radius)));
        p.extentX = uint32_t(std::min(float(p.width), std::ceil(std::max(p.ax, p.bx) + p.radius + 1))) - p.offsetX;
        p.extentY = uint32_t(std::min(float(p.height), std::ceil(std::max(p.ay, p.by) + p.radius + 1))) - p.offsetY;
        dispatch(0, p.extentX, p.extentY); computeBarrier();
    }
    if (reset != Reset::None) {
        vkCmdFillBuffer(cmd, m_field, 0, GetFieldHalfBytes() * 2, 0);
        p.fieldRead = m_fieldRead = 0;
        m_snapshotReady = false;
    }
    if (reset != Reset::None) {
        VkMemoryBarrier fromTransfer{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        fromTransfer.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        fromTransfer.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0, 1, &fromTransfer, 0, nullptr, 0, nullptr);
    }
    if (steps) {
        // The second snapshot half retains the complete previous simulation
        // state for temporal coverage interpolation, independently of the
        // post-reaction connectivity snapshot in the first half.
        VkMemoryBarrier history{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        history.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
        history.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
            0,1,&history,0,nullptr,0,nullptr);
        VkBufferCopy previous{0,GetCellBytes(),GetCellBytes()};
        vkCmdCopyBuffer(cmd,m_cells,m_snapshot,1,&previous);
        history.srcAccessMask=VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        history.dstAccessMask=VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0,1,&history,0,nullptr,0,nullptr);
        auto fieldPass = [&](uint32_t stage) {
            p.fieldStage = stage; dispatch(4, p.fieldWidth, p.fieldHeight);
            computeBarrier(); p.fieldRead ^= 1u;
        };
        fieldPass(0); // gather material, advect/damp velocity, forces and heat
        fieldPass(1); // divergence, reset pressure
        for (uint32_t i = 0; i < 6; ++i) fieldPass(2); // coarse pressure Jacobi
        fieldPass(3); // subtract pressure gradient
        m_fieldRead = p.fieldRead;
    }
    for (uint32_t i = 0; i < std::min(steps, 16u); ++i) {
        p.tick = m_tick++; p.phase = p.tick & 3u;
        dispatch(1, p.width, p.height); computeBarrier();
    }
    if (steps) {
        p.extentX = 0; dispatch(3, p.width, 1); computeBarrier(); // liquid vacancy collapse
        // Take the snapshot after reactions and settling, so newly created
        // solids cannot be bypassed by this tick's nonlocal liquid transport.
        VkMemoryBarrier transfer{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        transfer.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; transfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 1, &transfer, 0, nullptr, 0, nullptr);
        VkBufferCopy copy{0, 0, GetCellBytes()}; vkCmdCopyBuffer(cmd, m_cells, m_snapshot, 1, &copy);
        m_snapshotReady = true;
        transfer.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; transfer.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0, 1, &transfer, 0, nullptr, 0, nullptr);
        // A fixed long stride leaves its own long-wave surface modes intact.
        // Mix adjacent columns and a fresh long distance every tick instead.
        uint32_t mixed = m_tick * 747796405u; mixed ^= mixed >> 16;
        const uint32_t longStride = 2u + mixed % std::max(1u, p.width / 2 - 1);
        for (uint32_t stride : {1u, longStride}) {
            p.extentX = stride; p.phase = stride;
            dispatch(3, p.width, 1); computeBarrier();
        }
    }
    vkCmdFillBuffer(cmd, slot.counters, 0, 4, 0);
    VkBufferMemoryBarrier counter{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    counter.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; counter.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    counter.srcQueueFamilyIndex = counter.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    counter.buffer = slot.counters; counter.size = 4;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        0, 0, nullptr, 1, &counter, 0, nullptr);
    if (m_queries) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, m_queries, frame * 3 + 1);
    p.tick = m_tick;
    if (!m_snapshotReady || reset != Reset::None) p.interpolation = 1;
    dispatch(2, p.width, p.height);
    if (m_queries) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, m_queries, frame * 3 + 2);
    memory.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    memory.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &memory, 0, nullptr, 0, nullptr);
    slot.submitted = true; m_initialized = true; m_lastShowFlow = m_environment.showFlow;
    m_lastInterpolation = m_environment.interpolation;
}

void GpuPowderSimulation::Cleanup() {
    if (!m_device) return;
    if (m_cells || m_image || m_pipeline[0]) vkDeviceWaitIdle(m_device);
    for (auto& slot : m_slots) {
        if (slot.mapped) vkUnmapMemory(m_device, slot.memory);
        if (slot.counters) vkDestroyBuffer(m_device, slot.counters, nullptr);
        if (slot.memory) vkFreeMemory(m_device, slot.memory, nullptr);
    }
    if (m_queries) vkDestroyQueryPool(m_device, m_queries, nullptr);
    if (m_pool) vkDestroyDescriptorPool(m_device, m_pool, nullptr);
    for (auto pipeline : m_pipeline) if (pipeline) vkDestroyPipeline(m_device, pipeline, nullptr);
    if (m_layout) vkDestroyPipelineLayout(m_device, m_layout, nullptr);
    if (m_setLayout) vkDestroyDescriptorSetLayout(m_device, m_setLayout, nullptr);
    if (m_sampler) vkDestroySampler(m_device, m_sampler, nullptr);
    if (m_view) vkDestroyImageView(m_device, m_view, nullptr);
    if (m_image) vkDestroyImage(m_device, m_image, nullptr);
    if (m_imageMemory) vkFreeMemory(m_device, m_imageMemory, nullptr);
    if (m_cells) vkDestroyBuffer(m_device, m_cells, nullptr);
    if (m_cellMemory) vkFreeMemory(m_device, m_cellMemory, nullptr);
    if (m_snapshot) vkDestroyBuffer(m_device, m_snapshot, nullptr);
    if (m_snapshotMemory) vkFreeMemory(m_device, m_snapshotMemory, nullptr);
    if (m_field) vkDestroyBuffer(m_device, m_field, nullptr);
    if (m_fieldMemory) vkFreeMemory(m_device, m_fieldMemory, nullptr);
    m_device = VK_NULL_HANDLE; m_physical = VK_NULL_HANDLE;
    m_cells = VK_NULL_HANDLE; m_cellMemory = m_imageMemory = VK_NULL_HANDLE;
    m_snapshot = m_field = VK_NULL_HANDLE; m_snapshotMemory = m_fieldMemory = VK_NULL_HANDLE;
    m_fieldRead = 0; m_lastShowFlow = false;
    m_snapshotReady = false; m_lastInterpolation = 1;
    m_image = VK_NULL_HANDLE; m_view = VK_NULL_HANDLE; m_sampler = VK_NULL_HANDLE;
    m_pool = VK_NULL_HANDLE; m_setLayout = VK_NULL_HANDLE; m_layout = VK_NULL_HANDLE;
    m_pipeline.fill(VK_NULL_HANDLE); m_texture = VK_NULL_HANDLE; m_queries = VK_NULL_HANDLE;
    m_slots.clear(); m_sets.clear(); m_statistics = {}; m_initialized = false;
}
}
