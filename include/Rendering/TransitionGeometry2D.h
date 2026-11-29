#pragma once
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

namespace Rendering2D {
// Convex pieces of a diagonal diamond wipe. Texture-tile boundaries are split
// too, so a repeating pattern can use a subregion of any ordinary sprite atlas.
struct MaskPiece { std::vector<glm::vec2> points; glm::vec2 tile; };
inline std::vector<glm::vec2> ClipHalfPlane(const std::vector<glm::vec2>& polygon, glm::vec2 normal, float limit) {
    std::vector<glm::vec2> out;
    if (polygon.empty()) return out;
    auto a = polygon.back();
    float da = glm::dot(a, normal)-limit;
    for (auto b : polygon) {
        const float db = glm::dot(b, normal)-limit;
        if ((da <= 0) != (db <= 0)) out.push_back(a+(b-a)*(da/(da-db)));
        if (db <= 0) out.push_back(b);
        a = b; da = db;
    }
    return out;
}
inline std::vector<MaskPiece> DiamondWipe(glm::vec2 size, float progress, float divisions = 10, float tiles = 8) {
    std::vector<MaskPiece> out;
    if (size.x <= 0 || size.y <= 0 || divisions <= 0 || tiles <= 0 || progress <= 0) return out;
    const glm::vec2 extent = size / std::max(size.x, size.y);
    for (int y = 0; y < int(std::ceil(extent.y*divisions)); ++y)
        for (int x = 0; x < int(std::ceil(extent.x*divisions)); ++x) {
            const glm::vec2 lo = glm::vec2(x,y)/divisions;
            const glm::vec2 hi = glm::min(lo+glm::vec2(1/divisions), extent);
            const float r = 3*std::min(progress,1.0f)-(x+y)/divisions;
            if (r <= 0) continue;
            std::vector<glm::vec2> p{lo, {hi.x,lo.y}, hi, {lo.x,hi.y}};
            const auto center = lo+glm::vec2(.5f/divisions);
            for (const auto n : {glm::vec2(1,1), glm::vec2(-1,1), glm::vec2(1,-1), glm::vec2(-1,-1)})
                p = ClipHalfPlane(p, n, glm::dot(center,n)+r/divisions);
            for (int ty = int(std::floor(lo.y*tiles)); ty < int(std::ceil(hi.y*tiles)); ++ty)
                for (int tx = int(std::floor(lo.x*tiles)); tx < int(std::ceil(hi.x*tiles)); ++tx) {
                    auto piece = p;
                    piece = ClipHalfPlane(piece, {1,0}, (tx+1)/tiles);
                    piece = ClipHalfPlane(piece, {-1,0}, -tx/tiles);
                    piece = ClipHalfPlane(piece, {0,1}, (ty+1)/tiles);
                    piece = ClipHalfPlane(piece, {0,-1}, -ty/tiles);
                    if (piece.size() >= 3) out.push_back({std::move(piece), glm::vec2(tx,ty)});
                }
        }
    return out;
}
} // namespace Rendering2D
