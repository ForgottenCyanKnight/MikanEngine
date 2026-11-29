#pragma once
#include <cmath>
#include <stdexcept>
namespace Gameplay2D::Roguelike {
struct Bounds {
    float minX = 0, minY = 0, maxX = 0, maxY = 0;
};
inline bool WantsResidency(Bounds object, Bounds view, bool resident, float loadMargin = 2,
                           float keepMargin = 5) {
    auto valid = [](Bounds b) {
        return std::isfinite(b.minX) && std::isfinite(b.minY) && std::isfinite(b.maxX) &&
               std::isfinite(b.maxY) && b.minX <= b.maxX && b.minY <= b.maxY;
    };
    if (!valid(object) || !valid(view) || !std::isfinite(loadMargin) ||
        !std::isfinite(keepMargin) || loadMargin < 0 || keepMargin < loadMargin)
        throw std::invalid_argument("Invalid streaming bounds");
    const float m = resident ? keepMargin : loadMargin;
    return object.minX <= view.maxX + m && object.maxX >= view.minX - m &&
           object.minY <= view.maxY + m && object.maxY >= view.minY - m;
}
} // namespace Gameplay2D::Roguelike
