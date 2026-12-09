#pragma once

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>

namespace VoxelCollision {

inline constexpr float ContactEpsilon = 0.0001f;

// Blocks occupy [cell, cell + 1]. Face contact alone does not count as overlap.
inline glm::ivec3 FirstCell(glm::vec3 min)
{
    return glm::ivec3(glm::floor(min + ContactEpsilon));
}

inline glm::ivec3 LastCell(glm::vec3 max)
{
    return glm::ivec3(glm::ceil(max - ContactEpsilon)) - 1;
}

template<class IsSolid>
glm::vec3 ClipMovement(glm::vec3 min, glm::vec3 max, glm::vec3 movement, IsSolid isSolid)
{
    // Resolve vertical contact first and let the body slide along horizontal faces.
    const int firstHorizontal = std::abs(movement.x) >= std::abs(movement.z) ? 0 : 2;
    const int axes[] = {1, firstHorizontal, 2 - firstHorizontal};
    glm::ivec3 lower = FirstCell(min);
    glm::ivec3 upper = LastCell(max);
    for (int axis : axes) {
        float& distance = movement[axis];
        if (distance == 0.0f) continue;

        const bool positive = distance > 0.0f;
        const float edge = positive ? max[axis] : min[axis];
        const auto slice = [&](float position) {
            return positive ? int(std::floor(position + ContactEpsilon))
                            : int(std::ceil(position - ContactEpsilon)) - 1;
        };
        const int first = slice(edge);
        const int last = slice(edge + distance);
        const int step = positive ? 1 : -1;
        const int u = (axis + 1) % 3;
        const int v = (axis + 2) % 3;

        // Scan only the slices crossed by the leading face, starting with the nearest.
        bool blocked = false;
        for (int layer = first; !blocked && layer != last + step; layer += step) {
            glm::ivec3 cell{};
            cell[axis] = layer;
            for (cell[u] = lower[u]; cell[u] <= upper[u] && !blocked; ++cell[u]) {
                for (cell[v] = lower[v]; cell[v] <= upper[v]; ++cell[v]) {
                    if (!isSolid(cell)) continue;
                    const float gap = float(positive ? layer : layer + 1) - edge;
                    distance = positive ? std::clamp(gap, 0.0f, distance)
                                        : std::clamp(gap, distance, 0.0f);
                    blocked = true;
                    break;
                }
            }
        }
        min[axis] += distance;
        max[axis] += distance;
        lower[axis] = int(std::floor(min[axis] + ContactEpsilon));
        upper[axis] = int(std::ceil(max[axis] - ContactEpsilon)) - 1;
    }
    return movement;
}

} // namespace VoxelCollision
