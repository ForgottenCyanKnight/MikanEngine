// Chunk.h
#ifndef CHUNK_H
#define CHUNK_H
#pragma once
#include <glm/glm.hpp>
#include <cassert>
#include <vector>
#include <cstdint>
#include "World/BlockManager.h"
#include "FastNoiseLite.h"
#include "AABB.h"
#include "World/WorldTypes.h"

struct DrawElementsIndirectCommand {
    uint32_t vertexCount;    // 每个实例的顶点数
    uint32_t instanceCount;  // 实例数量
    uint32_t firstIndex;     // 索引缓冲区中的起始索引
    uint32_t baseVertex;     // 顶点缓冲区中的基础顶点
    uint32_t baseInstance;   // 实例数据的基础索引
};

class Chunk {
public:
    static const int SIZE = 16, HEIGHT = 256;
    static constexpr int FLAT_SURFACE_Y = HEIGHT / 2 + 1;
    int lodLevel = 0;
    int requestedLodLevel = -1;
    uint64_t meshRequest = 0;
    uint64_t publishedMeshRevision = 0;

    // The flattened visible-face query returns world-space centers.
    struct FaceInstance {
        float posX, posY, posZ;
        uint32_t packedData;

        FaceInstance(const glm::vec3& center, uint32_t data)
            : posX(center.x), posY(center.y), posZ(center.z), packedData(data) {}

        FaceInstance(const glm::vec3& center, uint8_t face, uint8_t type,
                     uint8_t uv, const glm::vec2& size)
            : FaceInstance(center, PackData(face, type, uv, size)) {}

        static uint32_t PackData(uint8_t face, uint8_t type, uint8_t uv, const glm::vec2& size) {
            const uint32_t width = static_cast<uint32_t>(size.x - 1.0f) & 0xF;
            const uint32_t height = static_cast<uint32_t>(size.y - 1.0f) & 0xF;
            return face | (static_cast<uint32_t>(type) << 8) |
                (static_cast<uint32_t>(uv) << 16) | (width << 24) | (height << 28);
        }
    };

    struct PackedFaceInstance {
        // Half-cell units, shared with voxel_world_face.glsl. Bias Y to retain
        // faces lowered below zero by the coarse LOD mesh.
        static constexpr uint32_t HorizontalBits = 11;
        static constexpr uint32_t VerticalBits = 10;
        static constexpr uint32_t HorizontalMask = (1u << HorizontalBits) - 1u;
        static constexpr uint32_t VerticalMask = (1u << VerticalBits) - 1u;
        static constexpr uint32_t VerticalBias = 8;

        uint32_t packedPosition;
        uint32_t packedData;

        PackedFaceInstance(const glm::vec3& localCenter, uint8_t face, uint8_t type,
                           uint8_t uv, const glm::vec2& size)
            : packedData(FaceInstance::PackData(face, type, uv, size))
        {
            const glm::vec3 units = localCenter * 2.0f;
            assert(units.x >= 0 && units.x <= SIZE * 2);
            assert(units.z >= 0 && units.z <= SIZE * 2);
            assert(units.y >= -static_cast<float>(VerticalBias) &&
                   units.y <= VerticalMask - VerticalBias);
            const auto center = glm::ivec3(units);
            assert(glm::vec3(center) == units);
            packedPosition = PackHorizontal(center.x, center.z) |
                (static_cast<uint32_t>(center.y + static_cast<int>(VerticalBias)) << HorizontalBits);
        }

        static uint32_t PackHorizontal(uint32_t x, uint32_t z) {
            return x | (z << (HorizontalBits + VerticalBits));
        }

        glm::vec3 LocalCenter() const {
            return 0.5f * glm::vec3(packedPosition & HorizontalMask,
                static_cast<int>((packedPosition >> HorizontalBits) & VerticalMask) -
                    static_cast<int>(VerticalBias),
                packedPosition >> (HorizontalBits + VerticalBits));
        }
    };
    static_assert(sizeof(PackedFaceInstance) == 8);
    std::vector<PackedFaceInstance> faceInstances;

    int chunkX, chunkZ; 
    glm::ivec2 GetChunkCoords() const { return { chunkX, chunkZ }; } 
    std::vector<PackedFaceInstance> opaqueFaceInstances;
    std::vector<PackedFaceInstance> transparentFaceInstances;
    std::vector<PackedFaceInstance> alphaFaceInstances;
    std::vector<PackedFaceInstance> plantFaceInstances;

    using TerrainType = ConfigTerrainType;

    enum BiomeType {
        DESERT,
        PLAINS,
        MOUNTAINS,
        SNOWY,
        OCEAN,
        RIVER,
        BEACH,
        LAKE
    };
    static const int SEA_LEVEL = 100;  // 海平面高度

    static inline int index(int x, int y, int z) {
        return x + z * SIZE + y * SIZE * SIZE;
    }

    // 新增：获取区块中心坐标
    glm::vec3 GetCenter() const {
        return glm::vec3(
            chunkX + SIZE / 2.0f,
            HEIGHT / 2.0f,
            chunkZ + SIZE / 2.0f
        );
    }

    Chunk();
    ~Chunk() = default;
    float lastMeshDistance = -1.0f; // 上次生成网格时的距离
    void Generate(int x, int z);
    void Generate(int x, int z, TerrainType type);
    void Clear();
    bool needsMeshUpdate = true; // 原有标记
    bool dataDirty = true;       // 新增数据变化标记
    uint8_t blocks[SIZE * HEIGHT * SIZE] = { 0 };
    uint8_t lightData[SIZE * HEIGHT * SIZE] = { 0 }; // 新增光照数据数组
    std::array<bool, 4> dirtyEdges = { false, false, false, false }; // 顺序: 东、西、南、北

    DrawElementsIndirectCommand GetDrawCommand() const {
        return {
            4,  // 每个面4个顶点
            visibleOpaqueCount, // 使用全局可见计数
            0,   // 起始索引
            0,   // 基础顶点
            0    // 基础实例
        };
    }

    // 修改可见计数
    uint32_t visibleOpaqueCount = 0;
    uint32_t visibleTransparentCount = 0;
    AABB GetAABB() const {
        glm::vec3 min(chunkX, 0.0f, chunkZ);
        glm::vec3 max(chunkX + SIZE, HEIGHT, chunkZ + SIZE);
        return { min, max };
    }
private:

    void GenerateFlatTerrain();
    void GeneratePerlinTerrain();
    void GenerateAdvancedTerrain();
    FastNoiseLite noiseGen;
};

#endif // CHUNK_H
