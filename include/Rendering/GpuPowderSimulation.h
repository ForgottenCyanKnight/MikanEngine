#pragma once
#include "Platform/Export.h"
#include <vulkan/vulkan.h>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace Rendering {

// Dense, GPU-resident falling-sand cellular particles. One uint32 per cell;
// disjoint local random edge updates need no per-particle objects/atomics.
// All Record calls and sampling must use the supplied graphics/compute queue
// family. Record is outside render passes, after the selected frame-slot fence.
class MIKAN_API GpuPowderSimulation {
public:
    enum Material : uint32_t { Erase, Sand, Water, Wall, Oil, Fire, Wood, Steam,
        Ice, Lava, Glass, Acid, Metal, Seed, Plant, Smoke, MaterialCount };
    enum class Reset : uint32_t { None, Empty, Landscape, Stress, Basin, Reactions };
    enum class Force : uint32_t { None, Wind, Vortex, Attract, Repel };
    struct Environment {
        float windX = 0, windY = 0;
        Force force = Force::None;
        float x = 0, y = 0, directionX = 1, directionY = 0, radius = 40, strength = 4;
        bool showFlow = false;
        float interpolation = 1;
    };
    struct Brush {
        float fromX = 0, fromY = 0, toX = 0, toY = 0, radius = 8;
        Material material = Sand;
    };
    struct Config { uint32_t width = 768, height = 432, frameSlots = 3; };
    struct Statistics {
        uint32_t activeCells = 0;
        uint64_t allocatedBytes = 0;
        double simulationMs = 0, colorMs = 0;
        bool timestampsSupported = false, timingAvailable = false;
        uint32_t dispatches = 0, droppedBrushes = 0;
    };
    using Shaders = std::array<std::vector<uint32_t>, 5>; // edit, move, color, liquid, field
    GpuPowderSimulation() = default;
    ~GpuPowderSimulation();
    GpuPowderSimulation(const GpuPowderSimulation&) = delete;
    GpuPowderSimulation& operator=(const GpuPowderSimulation&) = delete;
    bool Init(VkPhysicalDevice physical, VkDevice device, uint32_t queueFamily,
              const Config& config, const Shaders& shaders,
              VkDescriptorSetLayout textureLayout = VK_NULL_HANDLE);
    // Frame slot must not be reused until its previous submission has finished.
    // Zero substeps still accepts brushes and renders (interactive pause).
    void Record(VkCommandBuffer command, uint32_t frameSlot, uint32_t substeps,
                const std::vector<Brush>& brushes = {}, Reset reset = Reset::None);
    void Cleanup(); // wait once on resize/shutdown, never in Record
    void SetEnvironment(const Environment& environment);
    bool IsReady() const { return m_pipeline[0] != VK_NULL_HANDLE; }
    const std::string& Error() const { return m_error; }
    const Config& GetConfig() const { return m_config; }
    const Statistics& GetStatistics() const { return m_statistics; }
    VkDescriptorSet GetTexture() const { return m_texture; }
    VkImage GetImage() const { return m_image; }
    // Diagnostics only. Normal gameplay never downloads the particle grid.
    VkBuffer GetCellBuffer() const { return m_cells; }
    VkDeviceSize GetCellBytes() const { return VkDeviceSize(m_config.width) * m_config.height * 4; }
    VkBuffer GetFieldBuffer() const { return m_field; }
    uint32_t GetFieldWidth() const { return (m_config.width + 7) / 8; }
    uint32_t GetFieldHeight() const { return (m_config.height + 7) / 8; }
    VkDeviceSize GetFieldHalfBytes() const { return VkDeviceSize(GetFieldWidth()) * GetFieldHeight() * 32; }
    VkDeviceSize GetFieldOffset() const { return GetFieldHalfBytes() * m_fieldRead; }

private:
    struct Push {
        uint32_t width, height, tick, phase, mode, material;
        float ax, ay, bx, by, radius;
        uint32_t seed, offsetX, offsetY, extentX, extentY;
        uint32_t fieldWidth, fieldHeight, fieldRead, forceMode;
        float windX, windY, forceX, forceY;
        float forceDX, forceDY, forceRadius, forceStrength;
        uint32_t showFlow, fieldStage;
        float dt;
        float interpolation;
    };
    static_assert(sizeof(Push) == 128);
    void Require(VkResult result, const char* operation);
    uint32_t MemoryType(uint32_t mask, VkMemoryPropertyFlags flags);
    void Buffer(VkDeviceSize bytes, VkBufferUsageFlags usage, VkMemoryPropertyFlags flags,
                VkBuffer& buffer, VkDeviceMemory& memory);
    VkDevice m_device = VK_NULL_HANDLE;
    VkPhysicalDevice m_physical = VK_NULL_HANDLE;
    Config m_config;
    Statistics m_statistics;
    std::string m_error;
    VkBuffer m_cells = VK_NULL_HANDLE;
    VkDeviceMemory m_cellMemory = VK_NULL_HANDLE;
    VkBuffer m_snapshot = VK_NULL_HANDLE, m_field = VK_NULL_HANDLE;
    VkDeviceMemory m_snapshotMemory = VK_NULL_HANDLE, m_fieldMemory = VK_NULL_HANDLE;
    uint32_t m_fieldRead = 0;
    Environment m_environment;
    bool m_lastShowFlow = false;
    float m_lastInterpolation = 1;
    bool m_snapshotReady = false;
    VkImage m_image = VK_NULL_HANDLE;
    VkDeviceMemory m_imageMemory = VK_NULL_HANDLE;
    VkImageView m_view = VK_NULL_HANDLE;
    VkSampler m_sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_pool = VK_NULL_HANDLE;
    VkDescriptorSet m_texture = VK_NULL_HANDLE;
    VkPipelineLayout m_layout = VK_NULL_HANDLE;
    std::array<VkPipeline, 5> m_pipeline{};
    std::vector<VkDescriptorSet> m_sets;
    struct Slot {
        VkBuffer counters = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void* mapped = nullptr;
        bool submitted = false;
    };
    std::vector<Slot> m_slots;
    VkQueryPool m_queries = VK_NULL_HANDLE;
    uint32_t m_timestampBits = 0, m_tick = 0;
    float m_timestampPeriod = 0;
    bool m_initialized = false;
};
}
