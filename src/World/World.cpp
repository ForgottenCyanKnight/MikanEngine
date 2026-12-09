#include "World/World.h"
#include "World/VoxelCollision.h"
#include "Core/CpuStageTrace.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <span>
#include <string_view>

namespace {

enum class MeshMode { Lod, ExactGreedy, TieredGreedy };

MeshMode GetMeshMode() {
    static const auto mode = [] {
        const char* setting = std::getenv("MIKAN_VOXEL_GREEDY_ONLY");
        const std::string_view value = setting ? setting : "";
        if (value == "1") return MeshMode::ExactGreedy;
        if (value == "tiered") return MeshMode::TieredGreedy;
        return MeshMode::Lod;
    }();
    return mode;
}

int LodForChunk(const Chunk& chunk, const glm::vec3& cameraPos) {
    const glm::vec3 center(chunk.chunkX + Chunk::SIZE / 2.0f, Chunk::HEIGHT / 2.0f,
                           chunk.chunkZ + Chunk::SIZE / 2.0f);
    const float distance = glm::distance(center, cameraPos);
    constexpr int distanceInChunks[] = {0, 16, 32, 48, 72};
    constexpr float transitionBand = 4.0f;
    const int lastLod = GetMeshMode() == MeshMode::ExactGreedy ? 2 : static_cast<int>(std::size(distanceInChunks));
    for (int lod = 1; lod < lastLod; ++lod) {
        const float boundary = float(distanceInChunks[lod] * Chunk::SIZE);
        // Keep an existing tier while the camera moves within the boundary band.
        const int previous = chunk.requestedLodLevel;
        const float margin = previous < 0 ? 0.0f : (previous <= lod ? transitionBand : -transitionBand);
        if (distance < boundary + margin) return lod;
    }
    return lastLod;
}

int RequestedLod(const Chunk& chunk, const glm::vec3& cameraPos) {
    return chunk.requestedLodLevel >= 0 ? chunk.requestedLodLevel : LodForChunk(chunk, cameraPos);
}

int StepForLod(int lod) {
    if (GetMeshMode() == MeshMode::TieredGreedy) return 1;
    if (lod >= 4) return 4;
    return lod == 3 ? 2 : 1;
}

void ExtendRasterMeshBounds(AABB& bounds, const Chunk::PackedFaceInstance& face,
                            const glm::vec3& origin) {
    const glm::vec3 center = origin + face.LocalCenter();
    const float halfWidth = 0.5f * (1 + ((face.packedData >> 24) & 0xf));
    const float halfHeight = 0.5f * (1 + ((face.packedData >> 28) & 0xf));
    const uint32_t blockType = (face.packedData >> 8) & 0xff;
    const uint32_t direction = face.packedData & 0xff;

    // Match the centered unit quad and world.vert's face rotations. For crossed
    // vegetation both horizontal extents are bounded by half the face width.
    glm::vec3 extent(halfWidth, halfHeight, 0.0f);
    if (blockType == 13 || blockType == 14) {
        extent.z = halfWidth;
    } else if (direction == 2 || direction == 3) {
        extent = glm::vec3(0.0f, halfHeight, halfWidth);
    } else if (direction == 4 || direction == 5) {
        extent = glm::vec3(halfWidth, 0.0f, halfHeight);
    }
    bounds.Expand(center - extent);
    bounds.Expand(center + extent);
}
}

// 体素世界全局配置（WorldSystem 在创建世界时设置）
WorldConfig& GetWorldConfig() {
    static WorldConfig config;
    return config;
}

World::World(int radius)
    : id([] {
        static std::atomic<uint64_t> next{1};
        return next.fetch_add(1, std::memory_order_relaxed);
    }()), renderRadius(radius) {
    CalculateMaxUpdatesPerFrame();
}

std::optional<World::MeshSnapshot> World::CaptureChunkMeshes(uint64_t since) const {
    Core::CpuStageTrace timing("world.rt_mesh_snapshot");
    std::shared_lock lock(chunksMutex);
    if (since == meshRevision) return std::nullopt;
    MeshSnapshot snapshot{meshRevision, {}};
    snapshot.chunks.reserve(chunks.size());
    for (const auto& [coordinate, chunk] : chunks) {
        if (!chunk.publishedMeshRevision) continue;
        ChunkMesh mesh{coordinate, chunk.publishedMeshRevision, !chunk.alphaFaceInstances.empty(), {}};
        if (mesh.revision > since) {
            mesh.faces = chunk.opaqueFaceInstances;
            mesh.faces.insert(mesh.faces.end(), chunk.alphaFaceInstances.begin(), chunk.alphaFaceInstances.end());
            mesh.faces.insert(mesh.faces.end(), chunk.transparentFaceInstances.begin(), chunk.transparentFaceInstances.end());
        }
        snapshot.chunks.push_back(std::move(mesh));
    }
    return snapshot;
}

std::optional<World::RasterMeshUpdates> World::CaptureRasterMeshUpdates(uint64_t since) const {
    Core::CpuStageTrace timing("world.raster_mesh_updates");
    RasterMeshUpdates updates{};
    {
        Core::CpuStageTrace lockTiming("world.raster_snapshot_lock");
        std::optional<Core::CpuStageTrace> copyTiming;
        std::shared_lock lock(chunksMutex);
        lockTiming.Stop();
        if (since == meshRevision) return std::nullopt;
        copyTiming.emplace("world.raster_snapshot");

        updates.revision = meshRevision;
        updates.full = since == 0 || since < discardedRasterRevision || since > meshRevision;
        const auto appendMesh = [&updates](const std::pair<int, int>& coordinate, const Chunk& chunk) {
            updates.chunks.push_back({coordinate, chunk.publishedMeshRevision, {},
                {chunk.opaqueFaceInstances, chunk.alphaFaceInstances, chunk.transparentFaceInstances}});
        };

        if (updates.full) {
            updates.chunks.reserve(chunks.size());
            for (const auto& [coordinate, chunk] : chunks) {
                if (chunk.publishedMeshRevision != 0) appendMesh(coordinate, chunk);
            }
        } else {
            const auto first = std::upper_bound(rasterMeshChanges.begin(), rasterMeshChanges.end(), since,
                [](uint64_t revision, const RasterMeshChange& change) { return revision < change.revision; });
            std::unordered_set<std::pair<int, int>, ChunkCoordinateHash> seen;
            seen.reserve(static_cast<size_t>(rasterMeshChanges.end() - first));
            for (auto change = first; change != rasterMeshChanges.end(); ++change) {
                if (!seen.insert(change->coordinate).second) continue;
                const auto entry = chunks.find(change->coordinate);
                if (entry != chunks.end() && entry->second.publishedMeshRevision != 0) {
                    appendMesh(entry->first, entry->second);
                } else {
                    updates.chunks.push_back({change->coordinate, 0, {}, {}});
                }
            }
        }
        copyTiming->Stop();
    }

    {
        Core::CpuStageTrace boundsTiming("world.raster_bounds");
        for (auto& chunk : updates.chunks) {
            const glm::vec3 origin(chunk.coordinate.first * Chunk::SIZE, 0,
                                   chunk.coordinate.second * Chunk::SIZE);
            for (const auto& faces : chunk.faces) {
                for (const auto& face : faces) ExtendRasterMeshBounds(chunk.bounds, face, origin);
            }
        }
    }
    return updates;
}

void World::RecordRasterMeshChange(const std::pair<int, int>& coordinate) {
    constexpr size_t maxChanges = 8192;
    if (rasterMeshChanges.size() == maxChanges) {
        discardedRasterRevision = rasterMeshChanges.front().revision;
        rasterMeshChanges.pop_front();
    }
    rasterMeshChanges.push_back({meshRevision, coordinate});
}

void World::CalculateMaxUpdatesPerFrame() {
    JobSystem& scheduler = JobSystem::GetInstance();
    scheduler.Start();
    const unsigned int coreCount = static_cast<unsigned int>(
        std::max<std::size_t>(scheduler.WorkerCount(), 1));
    if (coreCount <= 4) {
        maxUpdatesPerFrame = 2; 
    }
    else if (coreCount <= 8) {
        maxUpdatesPerFrame = 4;  
    }
    else {
        maxUpdatesPerFrame = coreCount / 2;  
    }

    maxUpdatesPerFrame = std::max(1, maxUpdatesPerFrame);
    maxTerrainJobs = std::clamp<std::size_t>(coreCount / 2, 1, 8);
    terrainJobs.reserve(maxTerrainJobs);
}

World::~World() {
    WaitForAsyncWork();
}

void World::WaitForAsyncWork() {
    for (const TerrainJob& job : terrainJobs) job.ready.wait();
    WaitForMeshTasks();
}

World::HitResult World::RayCast(const glm::vec3& start, const glm::vec3& direction, float maxDistance) {
    HitResult result;
    if (glm::dot(direction, direction) == 0.0f) return result;
    std::shared_lock lock(chunksMutex);
    glm::vec3 rayDir = glm::normalize(direction);
    glm::vec3 rayStep(1.0f / fabs(rayDir.x), 1.0f / fabs(rayDir.y), 1.0f / fabs(rayDir.z));
    glm::ivec3 mapPos(floor(start.x), floor(start.y), floor(start.z));
    glm::vec3 deltaDist;
    glm::ivec3 step;

    int currentCx = std::numeric_limits<int>::max();
    int currentCz = std::numeric_limits<int>::max();
    Chunk* currentChunk = nullptr;

    for (int i = 0; i < 3; i++) {
        if (rayDir[i] < 0) {
            step[i] = -1;
            deltaDist[i] = (start[i] - mapPos[i]) * rayStep[i];
        }
        else {
            step[i] = 1;
            deltaDist[i] = (mapPos[i] + 1.0f - start[i]) * rayStep[i];
        }
    }

    float maxDist = 0.0f;
    glm::ivec3 lastPos = mapPos;

    while (maxDist < maxDistance) {
        uint8_t blockType = 0;
        constexpr int SIZE = Chunk::SIZE;
        constexpr int SIZE_MASK = SIZE - 1;

        if (mapPos.y >= 0 && mapPos.y < Chunk::HEIGHT) {
            int cx = (mapPos.x >= 0) ? (mapPos.x >> 4) : ((mapPos.x + 1) / SIZE - 1);
            int cz = (mapPos.z >= 0) ? (mapPos.z >> 4) : ((mapPos.z + 1) / SIZE - 1);

            if (cx != currentCx || cz != currentCz) {
                currentCx = cx;
                currentCz = cz;
                auto it = chunks.find({ cx, cz });
                currentChunk = (it != chunks.end()) ? &it->second : nullptr;
            }

            if (currentChunk) {
                int lx = mapPos.x & SIZE_MASK;
                int lz = mapPos.z & SIZE_MASK;

                if (lx < 0) lx += SIZE;
                if (lz < 0) lz += SIZE;

                blockType = currentChunk->blocks[Chunk::index(lx, mapPos.y, lz)];
            }
        }

        if (blockType != 0) {
            result.hit = true;
            result.position = mapPos;
            result.blockType = blockType;

            if (lastPos.x != mapPos.x) result.normal = glm::ivec3(lastPos.x - mapPos.x, 0, 0);
            else if (lastPos.y != mapPos.y) result.normal = glm::ivec3(0, lastPos.y - mapPos.y, 0);
            else if (lastPos.z != mapPos.z) result.normal = glm::ivec3(0, 0, lastPos.z - mapPos.z);

            return result;
        }

        lastPos = mapPos;

        if (deltaDist.x < deltaDist.y && deltaDist.x < deltaDist.z) {
            maxDist = deltaDist.x;
            deltaDist.x += rayStep.x;
            mapPos.x += step.x;
        }
        else if (deltaDist.y < deltaDist.z) {
            maxDist = deltaDist.y;
            deltaDist.y += rayStep.y;
            mapPos.y += step.y;
        }
        else {
            maxDist = deltaDist.z;
            deltaDist.z += rayStep.z;
            mapPos.z += step.z;
        }
    }

    return result;
}

std::vector<Chunk*> World::GetActiveChunks() {
    std::vector<Chunk*> result;
    for (auto& pair : chunks) {
        result.push_back(&pair.second);
    }
    return result;
}

size_t World::CollectVisibleFaces(const std::array<Plane, 6>& frustumPlanes,
                                  std::vector<Chunk::FaceInstance>& outOpaque,
                                  std::vector<Chunk::FaceInstance>& outAlpha,
                                  std::vector<Chunk::FaceInstance>& outTransparent)
{
    // 与网格 worker 线程的写回互斥（chunks[task] = chunkCopy）
    std::shared_lock<std::shared_mutex> lock(chunksMutex);

    bool hasFrustum = false;
    for (const auto& p : frustumPlanes) {
        if (p.normal != glm::vec3(0.0f)) { hasFrustum = true; break; }
    }

    outOpaque.clear();
    outAlpha.clear();
    outTransparent.clear();
    size_t total = 0;
    for (auto& [coord, chunk] : chunks) {
        (void)coord;
        if (hasFrustum && !chunk.GetAABB().IsInsideFrustum(frustumPlanes)) continue;

        const glm::vec3 origin(chunk.chunkX, 0, chunk.chunkZ);
        const auto append = [&origin, &total](const auto& source, auto& output) {
            for (const auto& face : source)
                output.emplace_back(origin + face.LocalCenter(), face.packedData);
            total += source.size();
        };
        append(chunk.opaqueFaceInstances, outOpaque);
        append(chunk.alphaFaceInstances, outAlpha);
        append(chunk.transparentFaceInstances, outTransparent);
    }
    return total;
}

uint8_t World::GetBlockAt(int x, int y, int z) const
{
    std::shared_lock<std::shared_mutex> lock(chunksMutex);
    return GetBlockAtUnlocked(x, y, z, BlockManager::AIR);
}

uint8_t World::GetBlockAtUnlocked(int x, int y, int z, uint8_t missingChunk) const
{
    if (y < 0 || y >= Chunk::HEIGHT) return BlockManager::AIR;
    constexpr int SIZE = Chunk::SIZE;
    int cx = (int)std::floor(x / (float)SIZE);
    int cz = (int)std::floor(z / (float)SIZE);
    auto it = chunks.find({ cx, cz });
    if (it == chunks.end()) return missingChunk;
    int lx = x - cx * SIZE;
    int lz = z - cz * SIZE;
    if (lx < 0) lx += SIZE;
    if (lz < 0) lz += SIZE;
    if (lx >= SIZE || lz >= SIZE) return 0;
    return it->second.blocks[Chunk::index(lx, y, lz)];
}

bool World::IsChunkLoaded(const glm::vec3& position) const
{
    const int x = static_cast<int>(std::floor(position.x / Chunk::SIZE));
    const int z = static_cast<int>(std::floor(position.z / Chunk::SIZE));
    std::shared_lock lock(chunksMutex);
    return chunks.contains({x, z});
}

bool World::IntersectsSolidBlocks(glm::vec3 min, glm::vec3 max) const
{
    const auto first = VoxelCollision::FirstCell(min);
    const auto last = VoxelCollision::LastCell(max);
    const auto& blocks = BlockManager::GetInstance();
    std::shared_lock lock(chunksMutex);
    for (int x = first.x; x <= last.x; ++x) {
        for (int z = first.z; z <= last.z; ++z) {
            for (int y = first.y; y <= last.y; ++y) {
                if (blocks.IsCollidable(GetBlockAtUnlocked(x, y, z, BlockManager::AIR))) return true;
            }
        }
    }
    return false;
}

glm::vec3 World::ClipBlockMovement(glm::vec3 min, glm::vec3 max, glm::vec3 movement) const
{
    const auto& blocks = BlockManager::GetInstance();
    constexpr int size = Chunk::SIZE;
    static_assert((size & (size - 1)) == 0);
    std::optional<std::pair<int, int>> cachedCoord;
    const Chunk* cachedChunk = nullptr;
    std::shared_lock lock(chunksMutex);
    return VoxelCollision::ClipMovement(min, max, movement, [&](glm::ivec3 cell) {
        if (cell.y < 0 || cell.y >= Chunk::HEIGHT) return false;
        const int localX = cell.x & (size - 1);
        const int localZ = cell.z & (size - 1);
        const auto coord = std::pair{(cell.x - localX) / size, (cell.z - localZ) / size};
        if (cachedCoord != coord) {
            cachedCoord = coord;
            const auto chunk = chunks.find(coord);
            cachedChunk = chunk == chunks.end() ? nullptr : &chunk->second;
        }
        // Wait at streaming boundaries instead of moving or falling through missing terrain.
        return cachedChunk == nullptr ||
               blocks.IsCollidable(cachedChunk->blocks[Chunk::index(localX, cell.y, localZ)]);
    });
}

void World::PlaceBlock(const glm::ivec3& position, int blockType) {
    std::lock_guard<std::mutex> lock(modificationMutex);
    modificationQueue.emplace(position.x, position.y, position.z, blockType);
}

void World::ProcessModifications() {
    std::lock_guard<std::mutex> lock(modificationMutex);
    if (modificationQueue.empty()) return;
    std::unique_lock chunkLock(chunksMutex);
    while (!modificationQueue.empty()) {
        auto [x, y, z, type] = modificationQueue.front();
        modificationQueue.pop();
        constexpr int SIZE = Chunk::SIZE;
        constexpr int SIZE_MASK = SIZE - 1;
        int cx = (x >= 0) ? (x >> 4) : ((x + 1) / SIZE - 1);
        int cz = (z >= 0) ? (z >> 4) : ((z + 1) / SIZE - 1);

        auto it = chunks.find({ cx, cz });
        if (it != chunks.end()) {
            int lx = x & SIZE_MASK;
            int lz = z & SIZE_MASK;
            if (lx < 0) lx += SIZE;
            if (lz < 0) lz += SIZE;

            if (lx >= 0 && lx < Chunk::SIZE &&
                lz >= 0 && lz < Chunk::SIZE &&
                y >= 0 && y < Chunk::HEIGHT)
            {
                int idx = Chunk::index(lx, y, lz);
                if (type < 0 || type > 255 || it->second.blocks[idx] == type) continue;
                it->second.blocks[idx] = static_cast<uint8_t>(type);
                blockEdits[it->first][idx] = static_cast<uint8_t>(type);

                // An edit anywhere in an edge LOD cell can change its coverage.
                const int step = StepForLod(RequestedLod(it->second, currentCameraPos));
                if (lx < step) MarkNeighborEdgeForUpdate(cx, cz, 1);
                if (lx >= Chunk::SIZE - step) MarkNeighborEdgeForUpdate(cx, cz, 0);
                if (lz < step) MarkNeighborEdgeForUpdate(cx, cz, 3);
                if (lz >= Chunk::SIZE - step) MarkNeighborEdgeForUpdate(cx, cz, 2);

                EnqueueChunkUpdate({ cx, cz });
            }
        }
    }
}

// 优化版本：只标记实际存在的邻居的对应边
void World::MarkNeighborEdgeForUpdate(int cx, int cz, int direction) {
    // direction: 0=东, 1=西, 2=北, 3=南
    // 对应邻居块在 dirtyEdges 中的索引需要反向（因为是从邻居的角度看）
    const std::array<std::pair<int, int>, 4> directions = { {
        {1, 0},   // 0: 东 (cx+1, cz)
        {-1, 0},  // 1: 西 (cx-1, cz)
        {0, 1},   // 2: 北 (cx, cz+1)
        {0, -1}   // 3: 南 (cx, cz-1)
    } };
    
    // 反向方向索引：从当前区块看的方向 -> 邻居区块看到的反向
    // 东(0) -> 西(1), 西(1) -> 东(0), 北(2) -> 南(3), 南(3) -> 北(2)
    const std::array<int, 4> reverseDirection = { 1, 0, 3, 2 };

    if (direction < 0 || direction >= 4) return;
    
    const auto& [dx, dz] = directions[direction];
    auto neighborCoord = std::make_pair(cx + dx, cz + dz);
    
    auto it = chunks.find(neighborCoord);
    if (it != chunks.end()) {
        // 标记邻居区块的对应边为脏
        it->second.dirtyEdges[reverseDirection[direction]] = true;
        it->second.needsMeshUpdate = true;
        EnqueueChunkUpdate(neighborCoord);
    }
}

void World::MarkNeighborsForUpdate(int cx, int cz) {
    // 标记所有4个方向的邻居（如果存在）- 现在使用优化版本
    for (int dir = 0; dir < 4; ++dir) {
        MarkNeighborEdgeForUpdate(cx, cz, dir);
    }


}

void World::EnqueueChunkUpdate(const std::pair<int, int>& coord) {
    auto it = chunks.find(coord);
    if (it == chunks.end()) return;
    it->second.meshRequest = ++meshRequest;
    it->second.needsMeshUpdate = true;
    inQueueChunks.insert(coord);
}

std::vector<Rect> UnifiedGreedyMesh(const std::vector<glm::ivec2>& positions, float mergeThreshold = 1.0f) {
    if (positions.empty()) return {};

    int minX = positions[0].x, maxX = positions[0].x;
    int minY = positions[0].y, maxY = positions[0].y;

    size_t i = 1;
    const size_t n = positions.size();
    for (; i + 3 < n; i += 4) {
        minX = std::min(minX, std::min(positions[i].x, std::min(positions[i + 1].x, positions[i + 2].x)));
        minX = std::min(minX, positions[i + 3].x);
        maxX = std::max(maxX, std::max(positions[i].x, std::max(positions[i + 1].x, positions[i + 2].x)));
        maxX = std::max(maxX, positions[i + 3].x);

        minY = std::min(minY, std::min(positions[i].y, std::min(positions[i + 1].y, positions[i + 2].y)));
        minY = std::min(minY, positions[i + 3].y);
        maxY = std::max(maxY, std::max(positions[i].y, std::max(positions[i + 1].y, positions[i + 2].y)));
        maxY = std::max(maxY, positions[i + 3].y);
    }

    for (; i < n; ++i) {
        minX = std::min(minX, positions[i].x);
        maxX = std::max(maxX, positions[i].x);
        minY = std::min(minY, positions[i].y);
        maxY = std::max(maxY, positions[i].y);
    }

    const int width = maxX - minX + 1;
    const int height = maxY - minY + 1;
    const int gridSize = width * height;

    // 防御（崩溃修复，不影响正常生成）：positions 坐标范围异常（width/height 溢出或过大）时
    // 放弃 greedy，避免 posToIndex 的 int 运算溢出导致越界访问损坏堆
    if (width <= 0 || height <= 0 || gridSize <= 0 || gridSize > 4096) {
        return {};
    }

    std::vector<uint8_t> grid(gridSize, 0);
    std::vector<uint8_t> visited(gridSize, 0);

    auto posToIndex = [width](int x, int y) {
        return y * width + x;
        };

    for (const auto& pos : positions) {
        const int x = pos.x - minX;
        const int y = pos.y - minY;
        if (x >= 0 && x < width && y >= 0 && y < height) {
            grid[posToIndex(x, y)] = 1;
        }
    }

    std::vector<Rect> rects;
    rects.reserve(std::min(gridSize / 16, 16)); 

    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width;) {
            const int idx = posToIndex(x, y);

            if (grid[idx] == 0 || visited[idx] != 0) {
                ++x;
                continue;
            }

            int startX = x;
            int endX = x;
            int currentEndX = x;
            int maxHeight = 1;

            while (endX < width && grid[posToIndex(endX, y)] && !visited[posToIndex(endX, y)]) {
                ++endX;
            }
            endX--; 
            currentEndX = endX;


            for (int y2 = y + 1; y2 < height; ++y2) {

                int validCount = 0;
                int totalCells = currentEndX - startX + 1;

                for (int x2 = startX; x2 <= currentEndX; ++x2) {
                    const int testIdx = posToIndex(x2, y2);
                    if (grid[testIdx] && !visited[testIdx]) {
                        validCount++;
                    }
                }

                bool shouldExtend = false;
                if (mergeThreshold >= 1.0f) {
                    shouldExtend = (validCount == totalCells);
                }
                else {
                    shouldExtend = (static_cast<float>(validCount) >= mergeThreshold * totalCells);
                }

                if (!shouldExtend) break;

                maxHeight++;

                int extendX = currentEndX + 1;
                while (extendX < width) {
                    const int testIdx = posToIndex(extendX, y2);
                    if (!grid[testIdx] || visited[testIdx]) break;
                    bool columnValid = true;
                    for (int h = 0; h < maxHeight; ++h) {
                        const int colIdx = posToIndex(extendX, y + h);
                        if (!grid[colIdx] || visited[colIdx]) {
                            columnValid = false;
                            break;
                        }
                    }

                    if (columnValid) {
                        extendX++;
                    }
                    else {
                        break;
                    }
                }
                extendX--; 
                if (extendX > currentEndX) {
                    currentEndX = extendX;
                }
            }

            for (int h = 0; h < maxHeight; ++h) {
                const int rowIdx = posToIndex(startX, y + h);
                int fillCount = currentEndX - startX + 1;
                // 防御（崩溃修复，不影响正常生成）：clamp 计数，确保 fill_n 不越界写 visited
                if (fillCount < 0) fillCount = 0;
                if (rowIdx < 0) fillCount = 0;
                if (rowIdx + fillCount > gridSize) fillCount = gridSize - rowIdx;
                if (fillCount > 0) {
                    std::fill_n(&visited[rowIdx], fillCount, 1);
                }
            }

            const int MAX_RECT_HEIGHT = 16;
            if (maxHeight > MAX_RECT_HEIGHT) {
                for (int h = 0; h < maxHeight; h += MAX_RECT_HEIGHT) {
                    int segH = std::min(MAX_RECT_HEIGHT, maxHeight - h);
                    rects.push_back({
                        startX + minX,
                        (y + h) + minY,
                        currentEndX - startX + 1,
                        segH
                        });
                }
            }
            else {
                rects.push_back({
                    startX + minX,
                    y + minY,
                    currentEndX - startX + 1,
                    maxHeight
                    });
            }

            x = currentEndX + 1;
        }
    }

    if (rects.empty()) return rects;

    std::vector<Rect> finalRects;
    finalRects.reserve(rects.size());
    finalRects.push_back(rects[0]);

    for (size_t i = 1; i < rects.size(); ++i) {
        Rect& last = finalRects.back();
        const Rect& current = rects[i];

        if (last.y == current.y &&
            last.height == current.height &&
            last.x + last.width == current.x) {
            last.width += current.width;
        }
        else {
            finalRects.push_back(current);
        }
    }

    return finalRects;
}

uint8_t GetFaceTextureIndex(uint8_t blockType, int face) {
    BlockManager& blockManager = BlockManager::GetInstance();
    static const BlockType* blockTypes = blockManager.GetBlockTypesArray();
    const BlockType& type = blockTypes[blockType];

    switch (face) {
    case 0: return type.frontTexIndex;
    case 1: return type.backTexIndex;
    case 2: return type.leftTexIndex;
    case 3: return type.rightTexIndex;
    case 4: return type.topTexIndex;
    case 5: return type.bottomTexIndex;
    default: return 0;
    }
}

static void SplitPackedFaceRects(const std::vector<Rect>& rects, int blockScale, std::vector<Rect>& output) {
    // FaceInstance stores extents of up to 16 world cells per axis.
    const int maxExtent = 16 / blockScale;
    output.clear();
    for (const auto& rect : rects) {
        for (int v = 0; v < rect.height; v += maxExtent) {
            for (int u = 0; u < rect.width; u += maxExtent) {
                output.push_back({rect.x + u, rect.y + v,
                    std::min(maxExtent, rect.width - u), std::min(maxExtent, rect.height - v)});
            }
        }
    }
}

namespace {
constexpr uint8_t kWaterBlock = BlockManager::WATER;

int LodYOffset(int step, Chunk::TerrainType terrain) {
    if (step == 1) return 0;
    if (terrain != FLAT) return -1;

    // Align the coarse cell containing the flat terrain's grass layer with
    // the top of that layer in the detailed mesh.
    const int remainder = Chunk::FLAT_SURFACE_Y % step;
    return remainder == 0 ? 0 : remainder - step;
}

bool IsPlantBlock(uint8_t type) {
    return type == 13 || type == 14;
}

bool ExposesWaterFace(uint8_t adjacent) {
    return adjacent == BlockManager::AIR || IsPlantBlock(adjacent);
}

template<class ReadBlock>
uint8_t SampleLodCell(ReadBlock readBlock, const glm::ivec3& origin, int step) {
    // Preserve the terrain mesher's material priority and minimum occupancy.
    std::array<uint8_t, 256> counts{};
    uint8_t dominant = 0;
    uint8_t mostCommon = 0;
    int occupied = 0;
    bool hasSand = false;
    int topWaterCells = 0;
    const int topY = origin.y + step - 1;
    for (int x = origin.x; x < origin.x + step; ++x) {
        for (int y = origin.y; y < origin.y + step; ++y) {
            for (int z = origin.z; z < origin.z + step; ++z) {
                const uint8_t type = readBlock(x, y, z);
                if (type == 0 || IsPlantBlock(type)) continue;
                if (type == 3) return 3;
                ++occupied;
                topWaterCells += type == kWaterBlock && y == topY;
                hasSand |= type == 8;
                if (const uint8_t count = ++counts[type]; count > mostCommon) {
                    dominant = type;
                    mostCommon = count;
                }
            }
        }
    }
    // A fully flooded top layer still represents water over a shallow bed.
    if (topWaterCells == step * step) return kWaterBlock;
    if (hasSand) return 8;
    return occupied >= 2 ? dominant : 0;
}

size_t LodCellIndex(const glm::ivec3& cell, int step) {
    const int width = Chunk::SIZE / step;
    return ((cell.x / step) * (Chunk::HEIGHT / step) + cell.y / step) * width + cell.z / step;
}

constexpr std::array<glm::ivec3, 6> kFaceDirections{{
    {0, 0, 1}, {0, 0, -1}, {-1, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, -1, 0}
}};

glm::ivec3 SideCell(int face, int u, int y, int step) {
    switch (face) {
    case 0: return {u, y, Chunk::SIZE - step};
    case 1: return {u, y, 0};
    case 2: return {0, y, u};
    default: return {Chunk::SIZE - step, y, u};
    }
}

struct MeshBorder {
    // The coarsest LOD reads four columns into the adjacent chunk.
    int step = 0;
    int firstX;
    int firstZ;
    int width;
    int depth;
    std::array<uint8_t, Chunk::HEIGHT * Chunk::SIZE * 4> blocks;

    void Capture(const Chunk& chunk, int face, int stride) {
        step = stride;
        const auto origin = SideCell(face, 0, 0, step);
        firstX = origin.x;
        firstZ = origin.z;
        width = face < 2 ? Chunk::SIZE : step;
        depth = face < 2 ? step : Chunk::SIZE;
        auto* row = blocks.data();
        for (int y = 0; y < Chunk::HEIGHT; ++y) {
            for (int z = firstZ; z < firstZ + depth; ++z, row += width) {
                std::copy_n(chunk.blocks + Chunk::index(firstX, y, z), width, row);
            }
        }
    }

    uint8_t Read(int x, int y, int z) const {
        return blocks[(y * depth + z - firstZ) * width + x - firstX];
    }
};

glm::vec3 LocalFaceCenter(int face, int fixed, const Rect& rect, int step) {
    const float u = (rect.x + rect.width * 0.5f) * step;
    const float v = (rect.y + rect.height * 0.5f) * step;
    if (face < 2) return {u, v, fixed};
    if (face < 4) return {fixed, v, u};
    return {u, fixed, v};
}

int BoundaryCoverage(uint8_t type) {
    if (type == 0 || IsPlantBlock(type)) return 0;
    if (type == kWaterBlock) return 1;
    if (type == 5 || type == 6) return 2;
    return 3;
}

bool KeepSideFace(uint8_t own, uint8_t adjacent, int step, int otherStep) {
    if (own == kWaterBlock) return ExposesWaterFace(adjacent);
    const int coverage = BoundaryCoverage(own);
    if (coverage == 0) return false;
    if (step != otherStep) return coverage > BoundaryCoverage(adjacent);
    if (step == 1) return own != adjacent && BoundaryCoverage(adjacent) < 3;
    return adjacent == BlockManager::AIR || adjacent == kWaterBlock;
}

void AppendMergedFaces(Chunk& chunk, uint8_t face, uint8_t type, uint8_t texture,
                       int fixed, int step, int yOffset, const std::vector<glm::ivec2>& cells,
                       std::vector<Rect>& split) {
    SplitPackedFaceRects(UnifiedGreedyMesh(cells, 1.0f), step, split);
    auto& instances = type == kWaterBlock ? chunk.transparentFaceInstances
        : (StepForLod(chunk.lodLevel) == 1 && (type == 6 || (type == 5 && chunk.lodLevel <= 1)))
            ? chunk.alphaFaceInstances : chunk.opaqueFaceInstances;
    for (const Rect& rect : split) {
        glm::vec3 center = LocalFaceCenter(face, fixed, rect, step);
        center.y += yOffset;
        instances.emplace_back(center, face, type, texture,
                               glm::vec2(rect.width * step, rect.height * step));
    }
}

void AppendChunkSides(Chunk& chunk, int step, std::span<const uint8_t> lodCells,
                      const std::array<MeshBorder, 4>& borders, Chunk::TerrainType terrain) {
    const int yOffset = LodYOffset(step, terrain);
    const bool alignWater = terrain == ADVANCED;
    const int waterYOffset = alignWater ? 0 : yOffset;
    std::array<uint8_t, Chunk::SIZE * Chunk::HEIGHT> neighborTypes;
    std::unordered_map<uint8_t, std::vector<glm::ivec2>> facesByType;
    std::vector<Rect> split;
    for (int face = 0; face < 4; ++face) {
        const MeshBorder& other = borders[face];
        const int otherStep = other.step;
        if (otherStep == 0) continue;
        const int edgeWidth = Chunk::SIZE / otherStep;
        const int edgeStep = std::min(step, otherStep);
        const int otherYOffset = LodYOffset(otherStep, terrain);
        const bool otherWaterUnshifted = alignWater && otherYOffset != 0;
        const auto readNeighbor = [&other](int x, int y, int z) { return other.Read(x, y, z); };

        // Sample each neighbor cell once at its own LOD, then compare coverage on
        // the finer grid along the shared plane.
        for (int y = 0; y < Chunk::HEIGHT; y += otherStep) {
            for (int u = 0; u < Chunk::SIZE; u += otherStep) {
                const glm::ivec3 cell = SideCell(face ^ 1, u, y, otherStep);
                neighborTypes[(y / otherStep) * edgeWidth + u / otherStep] = otherStep == 1
                    ? readNeighbor(cell.x, cell.y, cell.z) : SampleLodCell(readNeighbor, cell, otherStep);
            }
        }

        const auto neighborAt = [&](int u, int y) -> uint8_t {
            if (y < 0 || y >= Chunk::HEIGHT) return BlockManager::AIR;
            return neighborTypes[(y / otherStep) * edgeWidth + u / otherStep];
        };
        facesByType.clear();
        for (int y = step == 1 ? 1 : 0; y < Chunk::HEIGHT; y += edgeStep) {
            for (int u = 0; u < Chunk::SIZE; u += edgeStep) {
                const glm::ivec3 cell = SideCell(face, u, y, step);
                const uint8_t own = step == 1 ? chunk.blocks[Chunk::index(cell.x, cell.y, cell.z)]
                                              : lodCells[LodCellIndex(cell, step)];
                if (own == BlockManager::AIR || IsPlantBlock(own)) continue;

                // Water keeps its world height across LODs. Terrain still uses
                // the existing downshift, so check both neighbor grids at seams.
                const int worldY = y + (own == kWaterBlock ? waterYOffset : yOffset);
                uint8_t adjacent = neighborAt(u, worldY - otherYOffset);
                if (otherWaterUnshifted && (adjacent == kWaterBlock || ExposesWaterFace(adjacent))) {
                    adjacent = neighborAt(u, worldY) == kWaterBlock ? kWaterBlock : BlockManager::AIR;
                }
                if (KeepSideFace(own, adjacent, step, otherStep)) {
                    facesByType[own].emplace_back(u / edgeStep, y / edgeStep);
                }
            }
        }
        const int fixed = (face == 0 || face == 3) ? Chunk::SIZE : 0;
        for (const auto& [type, positions] : facesByType) {
            AppendMergedFaces(chunk, static_cast<uint8_t>(face), type, GetFaceTextureIndex(type, face),
                              fixed, edgeStep, type == kWaterBlock ? waterYOffset : yOffset, positions, split);
        }
    }
}

void GenerateLODMesh(Chunk* chunk, int step, const std::array<MeshBorder, 4>& borders,
                     Chunk::TerrainType terrain) {
    chunk->opaqueFaceInstances.clear();
    chunk->alphaFaceInstances.clear();
    chunk->transparentFaceInstances.clear();
    const int width = Chunk::SIZE / step;
    const int height = Chunk::HEIGHT / step;
    std::vector<uint8_t> cells(width * width * height);
    const auto readBlock = [chunk](int x, int y, int z) { return chunk->blocks[Chunk::index(x, y, z)]; };
    for (int x = 0; x < Chunk::SIZE; x += step) {
        for (int y = 0; y < Chunk::HEIGHT; y += step) {
            for (int z = 0; z < Chunk::SIZE; z += step) {
                const glm::ivec3 cell(x, y, z);
                cells[LodCellIndex(cell, step)] = SampleLodCell(readBlock, cell, step);
            }
        }
    }

    thread_local std::unordered_map<FaceGroupKey, std::vector<glm::ivec2>> faceGroups;
    faceGroups.clear();
    for (int x = 0; x < Chunk::SIZE; x += step) {
        for (int y = 0; y < Chunk::HEIGHT; y += step) {
            for (int z = 0; z < Chunk::SIZE; z += step) {
                const glm::ivec3 cell(x, y, z);
                const uint8_t type = cells[LodCellIndex(cell, step)];
                if (type == 0) continue;

                for (int face = 0; face < 6; ++face) {
                    const glm::ivec3 adjacent = cell + kFaceDirections[face] * step;
                    if (adjacent.x < 0 || adjacent.x >= Chunk::SIZE ||
                        adjacent.z < 0 || adjacent.z >= Chunk::SIZE) continue;
                    const uint8_t neighbor = (adjacent.y < 0 || adjacent.y >= Chunk::HEIGHT)
                        ? 0 : cells[LodCellIndex(adjacent, step)];
                    const bool visible = type == kWaterBlock ? ExposesWaterFace(neighbor)
                        : neighbor == BlockManager::AIR || neighbor == kWaterBlock;
                    if (!visible) continue;

                    const int fixed = face < 2 ? z + (face == 0 ? step : 0)
                                    : face < 4 ? x + (face == 3 ? step : 0)
                                               : y + (face == 4 ? step : 0);
                    const glm::ivec2 plane = face < 2 ? glm::ivec2(x, y)
                                           : face < 4 ? glm::ivec2(z, y) : glm::ivec2(x, z);
                    const FaceGroupKey key(face, type, GetFaceTextureIndex(type, face), fixed);
                    faceGroups[key].push_back(plane / step);
                }
            }
        }
    }

    std::vector<Rect> split;
    const int yOffset = LodYOffset(step, terrain);
    const int waterYOffset = terrain == ADVANCED ? 0 : yOffset;
    for (const auto& [key, positions] : faceGroups) {
        const auto face = static_cast<uint8_t>((key.key >> 48) & 0xff);
        const auto type = static_cast<uint8_t>((key.key >> 40) & 0xff);
        const auto texture = static_cast<uint8_t>((key.key >> 32) & 0xff);
        const int fixed = static_cast<int>(key.key & 0xffffffff);
        AppendMergedFaces(*chunk, face, type, texture, fixed, step,
                          type == kWaterBlock ? waterYOffset : yOffset, positions, split);
    }
    AppendChunkSides(*chunk, step, cells, borders, terrain);
}

void GenerateMesh(Chunk* chunk, const std::array<MeshBorder, 4>& borders,
                  const glm::vec3& cameraPos, Chunk::TerrainType terrain) {
    chunk->opaqueFaceInstances.clear();
    chunk->transparentFaceInstances.clear();
    chunk->alphaFaceInstances.clear();
    thread_local std::vector<Rect> rects;
    rects.clear();

    thread_local std::unordered_map<FaceGroupKey, std::vector<glm::ivec2>> faceGroups;
    faceGroups.clear();
    faceGroups.reserve(256);

    BlockManager& blockManager = BlockManager::GetInstance();
    static const BlockType* blockTypes = blockManager.GetBlockTypesArray();

    std::vector<glm::ivec3> plantPositions;

    const auto& dirs = kFaceDirections;
    const auto faceVisible = [](uint8_t type, uint8_t adjacent) {
        if (type == kWaterBlock) return ExposesWaterFace(adjacent);
        return adjacent != type && (adjacent == BlockManager::AIR || World::IsTransparent(adjacent));
    };
    const int lodLevel = RequestedLod(*chunk, cameraPos);
    const MeshMode meshMode = GetMeshMode();
    chunk->lodLevel = lodLevel;
    const glm::vec3 chunkCenter(chunk->chunkX + Chunk::SIZE / 2.0f, Chunk::HEIGHT / 2.0f,
                                chunk->chunkZ + Chunk::SIZE / 2.0f);
    const float distance = glm::distance(chunkCenter, cameraPos);
    const int step = StepForLod(lodLevel);
    if (step > 1) {
        GenerateLODMesh(chunk, step, borders, terrain);
        return;
    }

    // Chunk::index stores X contiguously. Visit each block and test each
    // neighbor once before putting visible faces into the greedy groups.
    for (int y = Chunk::HEIGHT - 1; y > 0; --y) {
        for (int z = 0; z < Chunk::SIZE; ++z) {
            for (int x = 0; x < Chunk::SIZE; ++x) {
                const uint8_t type = chunk->blocks[Chunk::index(x, y, z)];
                if (type == BlockManager::AIR) continue;
                if (IsPlantBlock(type)) {
                    if (lodLevel <= 1) plantPositions.emplace_back(x, y, z);
                    continue;
                }

                for (uint8_t face = 0; face < dirs.size(); ++face) {
                    const auto& dir = dirs[face];
                    const int nx = x + dir.x;
                    const int ny = y + dir.y;
                    const int nz = z + dir.z;
                    if (nx < 0 || nx >= Chunk::SIZE || nz < 0 || nz >= Chunk::SIZE) continue;
                    const uint8_t neighbor = ny >= Chunk::HEIGHT
                        ? BlockManager::AIR : chunk->blocks[Chunk::index(nx, ny, nz)];
                    if (!faceVisible(type, neighbor)) continue;

                    const int fixed = face < 2 ? z + (face == 0)
                                    : face < 4 ? x + (face == 3) : y + (face == 4);
                    const glm::ivec2 plane = face < 2 ? glm::ivec2(x, y)
                                           : face < 4 ? glm::ivec2(z, y) : glm::ivec2(x, z);
                    const FaceGroupKey key(face, type, GetFaceTextureIndex(type, face), fixed);
                    faceGroups[key].push_back(plane);
                }
            }
        }
    }
    std::vector<Rect> splitRects;
    for (auto& [key, positions] : faceGroups) {
        rects.clear();
        const uint8_t blockType = static_cast<uint8_t>((key.key >> 40) & 0xFF);
        if (blockType == kWaterBlock) {
            rects = UnifiedGreedyMesh(positions, 1.0f);
        } else if (meshMode == MeshMode::TieredGreedy) {
            const float threshold = lodLevel <= 1 ? 1.0f : (lodLevel == 2 ? 0.5f : 0.1f);
            rects = UnifiedGreedyMesh(positions, threshold);
        } else if (lodLevel > 0) {
            const float threshold = meshMode == MeshMode::Lod && lodLevel > 1 ? 0.5f : 1.0f;
            rects = UnifiedGreedyMesh(positions, threshold);
        }
        else {
            rects.reserve(positions.size());
            for (const auto& pos : positions) {
                rects.push_back({ pos.x, pos.y, 1, 1 });
            }
        }
        uint8_t faceData = static_cast<uint8_t>((key.key >> 48) & 0xFF);
        uint8_t uvIndex = static_cast<uint8_t>((key.key >> 32) & 0xFF);
        int fixedCoord = static_cast<int>(key.key & 0xFFFFFFFF);

        SplitPackedFaceRects(rects, 1, splitRects);
        for (const auto& rect : splitRects) {
            glm::vec2 size(rect.width, rect.height);
            const glm::vec3 center = LocalFaceCenter(faceData, fixedCoord, rect, 1);

            glm::vec2 clampedSize = glm::clamp(size, 1.0f, 16.0f);
            bool isAlphatest = ((blockType == 5 && lodLevel <= 1) || blockType == 6 || blockType == 13 || blockType == 14);
            bool isTransparent = (blockType == kWaterBlock);
            if (isAlphatest) {
                chunk->alphaFaceInstances.emplace_back(center, faceData, blockType, uvIndex, clampedSize);
            }
            else if (isTransparent) {
                chunk->transparentFaceInstances.emplace_back(center, faceData, blockType, uvIndex, clampedSize);
            }
            else {
                chunk->opaqueFaceInstances.emplace_back(center, faceData, blockType, uvIndex, clampedSize);
            }
        }
    }

    for (const auto& pos : plantPositions) {
        uint8_t plantType = chunk->blocks[Chunk::index(pos.x, pos.y, pos.z)];
        const BlockType& blockType = blockTypes[plantType];
        uint8_t uvIndex = blockType.rightTexIndex;
        //for (int i = 0;i < 4;i++) {
        chunk->alphaFaceInstances.emplace_back(
            glm::vec3(pos) + 0.5f,

            0,
            plantType,
            blockType.rightTexIndex,
            glm::vec2(1.0f)
        );
        //if (lodLevel == 1) {
        chunk->alphaFaceInstances.emplace_back(
            glm::vec3(pos) + 0.5f,

            2,
            plantType,
            blockType.rightTexIndex,
            glm::vec2(1.0f)
        );
        //}
    }

    AppendChunkSides(*chunk, 1, {}, borders, terrain);
    chunk->lastMeshDistance = distance;
    chunk->needsMeshUpdate = false;
}
} // namespace

namespace {
bool InStreamWindow(const std::pair<int, int>& coord, int x, int z, int64_t radius) {
    const int64_t dx = int64_t(coord.first) - x;
    const int64_t dz = int64_t(coord.second) - z;
    return std::abs(dx) <= radius && std::abs(dz) <= radius && dx * dx + dz * dz <= radius * radius;
}
}

void World::SubmitTerrainJob(const std::pair<int, int>& coord) {
    auto result = std::make_shared<ChunkMap::node_type>();
    const auto terrain = GetWorldConfig().terrainType;
    auto ready = JobSystem::GetInstance().Submit([coord, terrain, result] {
        Core::CpuStageTrace timing("world.generate_chunk");
        ChunkMap staging;
        const auto entry = staging.try_emplace(coord).first;
        entry->second.Generate(coord.first * Chunk::SIZE, coord.second * Chunk::SIZE, terrain);
        *result = staging.extract(entry);
    });
    terrainJobs.push_back({coord, std::move(result), std::move(ready)});
}

void World::CacheChunk(ChunkMap::node_type node) {
    if (chunkCache.size() >= MAX_CHUNK_CACHE) chunkCache.erase(chunkCache.begin());
    chunkCache.insert(std::move(node));
}

void World::ActivateChunk(ChunkMap::node_type node) {
    Core::CpuStageTrace timing("world.stream_activate_chunk");
    const auto entry = chunks.insert(std::move(node)).position;
    const auto& coord = entry->first;
    Chunk& chunk = entry->second;
    if (chunk.publishedMeshRevision != 0) {
        chunk.publishedMeshRevision = ++meshRevision;
        RecordRasterMeshChange(coord);
    } else if (const auto edits = blockEdits.find(coord); edits != blockEdits.end()) {
        for (const auto& [index, block] : edits->second) chunk.blocks[index] = block;
    }
    chunk.requestedLodLevel = LodForChunk(chunk, currentCameraPos);
    EnqueueChunkUpdate(coord);
    MarkNeighborsForUpdate(coord.first, coord.second);
}

void World::StreamChunks(int camChunkX, int camChunkZ, glm::ivec2 lead) {
    const bool rebuildWindow = !initialGenerationDone || streamedRadius != renderRadius;
    if (rebuildWindow || camChunkX != cachedCamChunkX || camChunkZ != cachedCamChunkZ) {
        Core::CpuStageTrace timing("world.stream_window");
        if (rebuildWindow) {
            Core::CpuStageTrace windowTiming("world.stream_build_window");
            const int64_t radius = renderRadius;
            streamOffsets.clear();
            for (int64_t dx = -radius; dx <= radius; ++dx) {
                for (int64_t dz = -radius; dz <= radius; ++dz) {
                    if (dx * dx + dz * dz <= radius * radius) {
                        streamOffsets.emplace_back(static_cast<int>(dx), static_cast<int>(dz));
                    }
                }
            }
            std::stable_sort(streamOffsets.begin(), streamOffsets.end(), [](const auto& a, const auto& b) {
                return int64_t(a.first) * a.first + int64_t(a.second) * a.second <
                       int64_t(b.first) * b.first + int64_t(b.second) * b.second;
            });
            chunks.reserve(std::max(chunks.size(), streamOffsets.size()));
            chunkCache.reserve(MAX_CHUNK_CACHE);
        }

        pendingUnloads.clear();
        for (const auto& [coord, chunk] : chunks) {
            if (!InStreamWindow(coord, camChunkX, camChunkZ, renderRadius)) pendingUnloads.push_back(coord);
        }
        cachedCamChunkX = camChunkX;
        cachedCamChunkZ = camChunkZ;
        streamedRadius = renderRadius;
        initialGenerationDone = true;
        nextStreamOffset = 0;
    }

    if (!pendingUnloads.empty()) {
        Core::CpuStageTrace timing("world.stream_unload");
        constexpr int maxUnloads = 16;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
        for (int count = 0; !pendingUnloads.empty() && count < maxUnloads; ++count) {
            if (count > 0 && std::chrono::steady_clock::now() >= deadline) break;
            const auto coord = pendingUnloads.back();
            pendingUnloads.pop_back();
            auto outgoing = chunks.extract(coord);
            if (outgoing.empty()) continue;
            inQueueChunks.erase(coord);
            if (outgoing.mapped().publishedMeshRevision != 0) {
                ++meshRevision;
                RecordRasterMeshChange(coord);
            }
            CacheChunk(std::move(outgoing));
            MarkNeighborsForUpdate(coord.first, coord.second);
        }
    }

    if (terrainJobs.empty() && nextStreamOffset == streamOffsets.size()) return;
    Core::CpuStageTrace timing("world.stream_load");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
    for (auto job = terrainJobs.begin(); job != terrainJobs.end();) {
        if (job->ready.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            ++job;
            continue;
        }
        job->ready.get();
        if (InStreamWindow(job->coord, camChunkX, camChunkZ, renderRadius)) {
            ActivateChunk(std::move(*job->result));
        } else {
            CacheChunk(std::move(*job->result));
        }
        job = terrainJobs.erase(job);
    }

    constexpr unsigned maxRestores = 16;
    unsigned restored = 0;
    const auto request = [&](const std::pair<int, int>& coord) {
        if (chunks.contains(coord)) return true;
        if (restored == maxRestores || std::chrono::steady_clock::now() >= deadline) return false;
        if (const auto cached = chunkCache.find(coord); cached != chunkCache.end()) {
            Core::CpuStageTrace restoreTiming("world.restore_cached_chunk");
            ActivateChunk(chunkCache.extract(cached));
            ++restored;
            return true;
        }
        const auto isPending = [&](const TerrainJob& job) { return job.coord == coord; };
        if (std::any_of(terrainJobs.begin(), terrainJobs.end(), isPending)) return true;
        if (terrainJobs.size() == maxTerrainJobs) return false;
        SubmitTerrainJob(coord);
        return true;
    };

    // Keep the camera's own chunk first, then prefetch a narrow strip in its path.
    request({camChunkX, camChunkZ});
    const int steps = std::max(std::abs(lead.x), std::abs(lead.y));
    const glm::ivec2 side = std::abs(lead.x) >= std::abs(lead.y) ? glm::ivec2(0, 1) : glm::ivec2(1, 0);
    for (int step = 1; step <= steps; ++step) {
        const glm::ivec2 forward(glm::round(glm::vec2(lead) * (float(step) / steps)));
        for (int lane : {0, -1, 1}) {
            const glm::ivec2 offset = forward + lane * side;
            const auto coord = std::pair{camChunkX + offset.x, camChunkZ + offset.y};
            if (InStreamWindow(coord, camChunkX, camChunkZ, renderRadius)) request(coord);
        }
    }
    for (; nextStreamOffset < streamOffsets.size(); ++nextStreamOffset) {
        const auto& [dx, dz] = streamOffsets[nextStreamOffset];
        if (!request({camChunkX + dx, camChunkZ + dz})) break;
    }
}

void World::Update(const glm::vec3& cameraPos, const std::array<Plane, 6>& frustumPlanes, float deltaTime) {
    Core::CpuStageTrace timing("world.update");
    ProcessModifications();

    const int camChunkX = static_cast<int>(std::floor(cameraPos.x / Chunk::SIZE));
    const int camChunkZ = static_cast<int>(std::floor(cameraPos.z / Chunk::SIZE));
    glm::vec2 lead(0.0f);
    {
        Core::CpuStageTrace lockTiming("world.stream_lock");
        std::unique_lock lock(chunksMutex);
        lockTiming.Stop();
        const bool cameraMoved = cameraPos != currentCameraPos;
        if (initialGenerationDone && deltaTime > 0.0f) {
            const glm::vec3 movement = cameraPos - currentCameraPos;
            const glm::vec2 horizontal(movement.x, movement.z);
            const float distance = glm::length(horizontal);
            if (distance > 0.0f) {
                constexpr float lookAheadSeconds = 0.65f;
                constexpr float maxLookAhead = 4.0f * Chunk::SIZE;
                lead = horizontal * std::min(lookAheadSeconds / deltaTime, maxLookAhead / distance);
            }
        }
        currentCameraPos = cameraPos;
        currentFrustumPlanes = frustumPlanes;
        lastFrustumPlanes = frustumPlanes;
        StreamChunks(camChunkX, camChunkZ, glm::ivec2(glm::round(lead / float(Chunk::SIZE))));

        if (cameraMoved) {
            Core::CpuStageTrace scanTiming("world.lod_scan");
            for (auto& [coord, chunk] : chunks) {
                const int lod = LodForChunk(chunk, cameraPos);
                const int previous = chunk.requestedLodLevel;
                if (previous == lod) continue;
                chunk.requestedLodLevel = lod;
                // Changing the sampling stride changes coverage on both sides of a seam.
                if (previous >= 0 && StepForLod(previous) != StepForLod(lod)) {
                    MarkNeighborsForUpdate(coord.first, coord.second);
                }
                if (previous >= 0 || !chunk.needsMeshUpdate) EnqueueChunkUpdate(coord);
            }
        }
    }
    ScheduleMeshJobs(lead);
}

void World::ScheduleMeshJobs(glm::vec2 lead) {
    Core::CpuStageTrace queueTiming("world.mesh_queue");
    if (inQueueChunks.empty()) return;
    std::lock_guard jobsLock(meshJobsMutex);
    std::erase_if(meshJobs, [](const MeshJob& job) {
        return job.ready.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    });
    const size_t inFlightLimit = 2 * static_cast<size_t>(maxUpdatesPerFrame);
    if (meshJobs.size() >= inFlightLimit) return;

    const glm::vec2 camera(currentCameraPos.x, currentCameraPos.z);
    const glm::vec2 lookAhead = camera + lead;
    std::vector<ChunkUpdateTask> pending;
    pending.reserve(inQueueChunks.size());
    for (const auto& coord : inQueueChunks) {
        const glm::vec2 center((coord.first + 0.5f) * Chunk::SIZE, (coord.second + 0.5f) * Chunk::SIZE);
        const glm::vec2 nearDelta = center - camera;
        const glm::vec2 aheadDelta = center - lookAhead;
        const float priority = std::min(glm::dot(nearDelta, nearDelta),
            glm::dot(aheadDelta, aheadDelta) + Chunk::SIZE * Chunk::SIZE);
        pending.emplace_back(coord.first, coord.second, priority);
    }
    std::make_heap(pending.begin(), pending.end());

    int submitted = 0;
    while (!pending.empty() && submitted < maxUpdatesPerFrame && meshJobs.size() < inFlightLimit) {
        std::pop_heap(pending.begin(), pending.end());
        const auto task = pending.back();
        pending.pop_back();
        if (std::any_of(meshJobs.begin(), meshJobs.end(), [&](const MeshJob& job) {
                return job.coord == task.coord;
            })) continue;
        inQueueChunks.erase(task.coord);

        bool needsMesh = false;
        {
            std::shared_lock lock(chunksMutex);
            const auto it = chunks.find(task.coord);
            needsMesh = it != chunks.end() && it->second.needsMeshUpdate;
        }
        if (needsMesh) {
            SubmitMeshTask(task.coord);
            ++submitted;
        }
    }
}

void World::SubmitMeshTask(const std::pair<int, int>& coord) {
    Core::CpuStageTrace timing("world.mesh_submit");
    auto ready = JobSystem::GetInstance().Submit([this, coord] {
        ProcessMeshTask(coord);
    });
    meshJobs.push_back({coord, std::move(ready)});
}

void World::WaitForMeshTasks() {
    std::vector<MeshJob> jobs;
    {
        std::lock_guard<std::mutex> lock(meshJobsMutex);
        jobs.swap(meshJobs);
    }
    for (const MeshJob& job : jobs) job.ready.wait();
}

void World::ProcessMeshTask(const std::pair<int, int>& task) {
    Chunk mesh;
    std::array<MeshBorder, 4> borders;
    glm::vec3 cameraPos;
    Chunk::TerrainType terrain;
    {
        Core::CpuStageTrace lockTiming("world.mesh_worker_lock");
        std::shared_lock lock(chunksMutex);
        lockTiming.Stop();
        const auto entry = chunks.find(task);
        if (entry == chunks.end() || !entry->second.needsMeshUpdate) return;
        Core::CpuStageTrace snapshotTiming("world.mesh_worker_snapshot");
        cameraPos = currentCameraPos;
        terrain = GetWorldConfig().terrainType;
        mesh.chunkX = entry->second.chunkX;
        mesh.chunkZ = entry->second.chunkZ;
        mesh.meshRequest = entry->second.meshRequest;
        mesh.requestedLodLevel = entry->second.requestedLodLevel;
        std::copy_n(entry->second.blocks, std::size(mesh.blocks), mesh.blocks);
        for (int face = 0; face < std::ssize(borders); ++face) {
            const auto direction = kFaceDirections[face];
            const auto neighbor = chunks.find({task.first + direction.x, task.second + direction.z});
            if (neighbor == chunks.end()) continue;
            const int step = StepForLod(RequestedLod(neighbor->second, cameraPos));
            borders[face].Capture(neighbor->second, face ^ 1, step);
        }
    }
    {
        Core::CpuStageTrace geometryTiming("world.mesh_geometry");
        GenerateMesh(&mesh, borders, cameraPos, terrain);
    }

    Core::CpuStageTrace lockTiming("world.mesh_publish_lock");
    std::optional<Core::CpuStageTrace> publishTiming;
    std::unique_lock lock(chunksMutex);
    lockTiming.Stop();
    const auto entry = chunks.find(task);
    if (entry == chunks.end() || !entry->second.needsMeshUpdate ||
        entry->second.meshRequest != mesh.meshRequest) return;

    publishTiming.emplace("world.mesh_publish");
    Chunk& chunk = entry->second;
    chunk.opaqueFaceInstances = std::move(mesh.opaqueFaceInstances);
    chunk.alphaFaceInstances = std::move(mesh.alphaFaceInstances);
    chunk.transparentFaceInstances = std::move(mesh.transparentFaceInstances);
    chunk.lastMeshDistance = mesh.lastMeshDistance;
    chunk.lodLevel = mesh.lodLevel;
    chunk.needsMeshUpdate = false;
    chunk.publishedMeshRevision = ++meshRevision;
    RecordRasterMeshChange(task);
    publishTiming->Stop();
}
