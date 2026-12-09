#ifndef WORLD_H
#define WORLD_H
#pragma once
#include <glm/glm.hpp>
#include "Core/JobSystem.h"
#include <optional>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <deque>
#include <queue>
#include <array>
#include <mutex>
#include <utility>
#include "World/Chunk.h"
#include "AABB.h"
#include <chrono>
#include <thread>
#include <future>
#include <memory>
#include <shared_mutex>
#include <atomic>
#include <tuple>
#include <limits>
#include <cassert>

struct FaceGroupKey {
    uint64_t key;

    FaceGroupKey(uint8_t faceData, uint8_t blockType, uint8_t uvIndex, int fixedCoord)
        : key((static_cast<uint64_t>(faceData) << 48) |
            (static_cast<uint64_t>(blockType) << 40) |
            (static_cast<uint64_t>(uvIndex) << 32) |
            (static_cast<uint32_t>(fixedCoord)))
    {
        assert(fixedCoord >= 0 && fixedCoord < (1 << 16));
    }

    bool operator==(const FaceGroupKey& other) const {
        return key == other.key;
    }
};

namespace std {
    template<>
    struct hash<FaceGroupKey> {
        size_t operator()(const FaceGroupKey& k) const {
            return std::hash<uint64_t>{}(k.key);
        }
    };
}

struct Rect {
    int x, y;
    int width, height;
};

struct ChunkCoordinateHash {
    size_t operator()(const std::pair<int, int>& coord) const noexcept {
        // Pack both signed coordinates independently before mixing the bits.
        uint64_t hash = (static_cast<uint64_t>(static_cast<uint32_t>(coord.first)) << 32) |
                        static_cast<uint32_t>(coord.second);
        hash = (hash ^ (hash >> 33)) * 0xff51afd7ed558ccdULL;
        hash = (hash ^ (hash >> 33)) * 0xc4ceb9fe1a85ec53ULL;
        return static_cast<size_t>(hash ^ (hash >> 33));
    }
};

using ChunkMap = std::unordered_map<std::pair<int, int>, Chunk, ChunkCoordinateHash>;

class World {
public:
    struct HitResult {
        bool hit = false;
        glm::ivec3 position{0};
        glm::ivec3 normal{0};
        uint8_t blockType = 0;
    };
    AABB aabb;
    bool meshGenerated = false;
    World(int radius);
    ~World();

    struct ChunkMesh {
        std::pair<int, int> coordinate;
        uint64_t revision;
        bool hasAlphaFaces;
        std::vector<Chunk::PackedFaceInstance> faces;
    };
    struct MeshSnapshot {
        uint64_t revision;
        std::vector<ChunkMesh> chunks;
    };
    struct RasterChunkUpdate {
        std::pair<int, int> coordinate;
        uint64_t revision = 0;
        AABB bounds;
        std::array<std::vector<Chunk::PackedFaceInstance>, 3> faces;
    };
    struct RasterMeshUpdates {
        uint64_t revision;
        bool full;
        std::vector<RasterChunkUpdate> chunks;
    };
    uint64_t GetId() const { return id; }
    // The snapshot lists all published chunks, with faces copied only for new revisions.
    std::optional<MeshSnapshot> CaptureChunkMeshes(uint64_t since) const;
    // Deltas contain changed meshes and removals (revision zero). A full update replaces the cache.
    std::optional<RasterMeshUpdates> CaptureRasterMeshUpdates(uint64_t since) const;
    // Wait for submitted terrain and mesh jobs. Update activates finished terrain.
    // The frame loop remains asynchronous; this is for teardown/tests and
    // explicit streaming barriers only.
    void WaitForAsyncWork();
    HitResult RayCast(const glm::vec3& start, const glm::vec3& direction, float maxDistance);
    std::vector<Chunk*> GetActiveChunks();
    void PlaceBlock(const glm::ivec3& position, int blockType);
    void Update(const glm::vec3& cameraPos, const std::array<Plane, 6>& frustumPlanes, float deltaTime = 0.0f);
    void SetStreamingRadius(int radius) { renderRadius = radius; }
    void CollectPointLights();
    struct PointLight {
        glm::vec3 position;
        glm::vec3 color;
        float intensity;
    };
    std::vector<PointLight> pointLights;
    static const int MAX_LIGHTS = 32;
    const std::vector<PointLight>& GetPointLights() const { return pointLights; }
    static bool IsTransparent(int neighborType) {
        return (neighborType == 5 || neighborType == 6 || neighborType == 13 || neighborType == 14 || neighborType == 12);
    }

    // 在内部锁保护下收集可见 chunk 的面数据（渲染线程调用，避免与网格 worker 线程写回竞争）
    // frustumPlanes 为空（全零）时不做视锥剔除。返回收集的总面数。
    // outOpaque: 不透明方块面；outAlpha: 植物/树叶面；outTransparent: 水面
    size_t CollectVisibleFaces(const std::array<Plane, 6>& frustumPlanes,
                               std::vector<Chunk::FaceInstance>& outOpaque,
                               std::vector<Chunk::FaceInstance>& outAlpha,
                               std::vector<Chunk::FaceInstance>& outTransparent);

    // 线程安全查询世界方块类型（锁内 find + 读；供碰撞检测等外部线程调用）
    uint8_t GetBlockAt(int x, int y, int z) const;
    bool IsChunkLoaded(const glm::vec3& position) const;
    bool IntersectsSolidBlocks(glm::vec3 min, glm::vec3 max) const;
    glm::vec3 ClipBlockMovement(glm::vec3 min, glm::vec3 max, glm::vec3 movement) const;
private:
    uint8_t GetBlockAtUnlocked(int x, int y, int z, uint8_t missingChunk) const;
    struct ChunkUpdateTask {
        std::pair<int, int> coord;
        float distance;

        ChunkUpdateTask(int x, int z, float d) : coord(x, z), distance(d) {}

        bool operator<(const ChunkUpdateTask& other) const {
            return distance > other.distance;
        }
    };

    void CalculateMaxUpdatesPerFrame();
    // Mesh jobs are submitted to the engine-wide scheduler. Keep the handles
    // until completion so World cannot be destroyed while a job still holds
    // its this-pointer.
    const uint64_t id;
    uint64_t meshRequest = 0;
    uint64_t meshRevision = 1;
    struct RasterMeshChange {
        uint64_t revision;
        std::pair<int, int> coordinate;
    };
    std::deque<RasterMeshChange> rasterMeshChanges;
    uint64_t discardedRasterRevision = 0;
    void RecordRasterMeshChange(const std::pair<int, int>& coordinate);
    int streamedRadius = 0;
    size_t nextStreamOffset = 0;
    std::vector<std::pair<int, int>> pendingUnloads;
    struct TerrainJob {
        std::pair<int, int> coord;
        std::shared_ptr<ChunkMap::node_type> result;
        JobSystem::JobHandle ready;
    };
    std::vector<TerrainJob> terrainJobs;
    size_t maxTerrainJobs = 1;
    void StreamChunks(int camChunkX, int camChunkZ, glm::ivec2 lead);
    void ScheduleMeshJobs(glm::vec2 lead);
    void SubmitTerrainJob(const std::pair<int, int>& coord);
    void ActivateChunk(ChunkMap::node_type node);
    void CacheChunk(ChunkMap::node_type node);
    // Preserve edits even when reducing the radius evicts a chunk from the bounded cache.
    std::unordered_map<std::pair<int, int>, std::unordered_map<int, uint8_t>, ChunkCoordinateHash> blockEdits;
    std::mutex meshJobsMutex;
    struct MeshJob {
        std::pair<int, int> coord;
        JobSystem::JobHandle ready;
    };
    std::vector<MeshJob> meshJobs;
    std::mutex instanceMutex;
    mutable std::shared_mutex chunksMutex; // 互斥锁（mutable：const 查询方法 GetBlockAt 也要加锁）
    void SubmitMeshTask(const std::pair<int, int>& coord);
    void WaitForMeshTasks();
    void ProcessMeshTask(const std::pair<int, int>& coord);
    int maxUpdatesPerFrame = 1;

    struct NeighborCache {
        Chunk* east = nullptr;
        Chunk* west = nullptr;
        Chunk* south = nullptr;
        Chunk* north = nullptr;
    };

    std::unordered_map<std::pair<int, int>, NeighborCache, ChunkCoordinateHash> neighborCacheMap;
    void UpdateNeighborCache(int cx, int cz);
    struct InstanceBuffers {
        uint32_t opaqueSSBO = 0;
        size_t opaqueCapacity = 0;
        size_t opaqueCount = 0;
        Chunk::FaceInstance* mappedOpaque = nullptr;

        uint32_t transparentSSBO = 0;
        size_t transparentCapacity = 0;
        size_t transparentCount = 0;
        Chunk::FaceInstance* mappedTransparent = nullptr;
    };

    InstanceBuffers instanceBuffers;

    std::vector<std::pair<int, int>> dirtyChunks;

    struct InstanceRange {
        size_t opaqueStart;
        size_t opaqueCount;
        size_t transparentStart;
        size_t transparentCount;
    };

    std::unordered_map<std::pair<int, int>, InstanceRange, ChunkCoordinateHash> chunkInstanceRanges;

    void ResizeInstanceBuffer(size_t requiredOpaque, size_t requiredTransparent);
    void UpdateChunkInstances(const std::pair<int, int>& coord, Chunk& chunk);
public:

    void AddPointLight(const PointLight& light) {
        if (pointLights.size() >= MAX_LIGHTS) {
            pointLights.erase(pointLights.begin());
        }
        pointLights.push_back(light);
    }
    void UpdatePhysics(float deltaTime);
    void CleanupPhysics();
    std::vector<PointLight> manualPointLights;
    void EnqueueChunkUpdate(const std::pair<int, int>& coord);
    void MarkNeighborsForUpdate(int cx, int cz);
    void MarkNeighborEdgeForUpdate(int cx, int cz, int direction);
    void ProcessModifications();
    ChunkMap chunks;
    std::unordered_set<std::pair<int, int>, ChunkCoordinateHash> inQueueChunks;
    std::mutex modificationMutex;
    std::queue<std::tuple<int, int, int, int>> modificationQueue;
    std::array<Plane, 6> currentFrustumPlanes;
    int renderRadius;
    bool isUpdating = false;
    glm::vec3 currentCameraPos{0.0f};
    std::vector<std::pair<int, int>> streamOffsets;
    int cachedCamChunkX = 0;
    int cachedCamChunkZ = 0;
    std::array<Plane, 6> lastFrustumPlanes;
    bool initialGenerationDone = false;
    ChunkMap chunkCache;
    const size_t MAX_CHUNK_CACHE = 1024;
};

#endif // WORLD_H
