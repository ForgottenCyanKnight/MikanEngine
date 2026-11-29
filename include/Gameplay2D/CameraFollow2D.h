#pragma once

#include <glm/glm.hpp>
#include <cmath>

namespace Gameplay2D {

// ProCamera2D's SmoothApproach filter, with its speed expressed as a smoothing
// time (speed = 1 / smoothness). previousTarget is an explicit input: callers
// choose whether to preserve the previous target or, as the reference does,
// write the previous smoothed position after each update.
//
// Algebraically identical to:
//   n = dt / smoothness;
//   v = (target - previousTarget) / n;
//   result = target - v + (position - previousTarget + v) * exp(-n);
// The rearrangement avoids subtracting enormous v terms for very small dt.
inline float SmoothCameraApproach(float position, float previousTarget,
                                  float target, float smoothness, float dt) {
    if (!std::isfinite(position) || !std::isfinite(previousTarget) ||
        !std::isfinite(target) || !std::isfinite(dt) || dt <= 0)
        return position;
    if (!std::isfinite(smoothness)) return position;
    if (smoothness <= 0) return target;

    const double n = double(dt) / double(smoothness);
    const double oneMinusExp = -std::expm1(-n);
    double expMinusAverage;
    if (n < 1e-3) {
        // exp(-n) - (1-exp(-n))/n = -n/2+n²/3-n³/8+n⁴/30-...
        expMinusAverage = n * (-.5 + n * (1.0 / 3.0 +
                          n * (-1.0 / 8.0 + n * (1.0 / 30.0 - n / 144.0))));
    } else {
        expMinusAverage = std::exp(-n) - oneMinusExp / n;
    }
    const double result = double(position) +
        (double(target) - double(position)) * oneMinusExp +
        (double(target) - double(previousTarget)) * expMinusAverage;
    return float(result);
}

inline glm::vec2 SmoothCameraApproach(glm::vec2 position, glm::vec2 previousTarget,
                                      glm::vec2 target, glm::vec2 smoothness, float dt) {
    return {
        SmoothCameraApproach(position.x, previousTarget.x, target.x, smoothness.x, dt),
        SmoothCameraApproach(position.y, previousTarget.y, target.y, smoothness.y, dt)
    };
}

} // namespace Gameplay2D
