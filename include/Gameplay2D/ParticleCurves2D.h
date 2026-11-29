#pragma once
// CPU-only particle curve data. Importers retain authored tangents and key
// times; callers supply a stable random value for each particle/property.
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace Gameplay2D {

struct HermiteKey2D {
    float time = 0, value = 0, inSlope = 0, outSlope = 0;
};
struct Curve2D {
    // Keys are stored in ascending time order, as in the authored source.
    std::vector<HermiteKey2D> keys;
};
struct MinMaxCurve2D {
    // 0: constant, 1: curve, 2: two curves, 3: two constants.
    int mode = 0;
    float scalar = 1;
    Curve2D minCurve, maxCurve;
};

namespace ParticleCurveDetail {
inline float Unit(float value) {
    return std::isnan(value) ? 0.f : std::clamp(value, 0.f, 1.f);
}
}

inline float EvalHermiteCurve(const Curve2D& curve, float time, float fallback = 0) {
    const auto& keys = curve.keys;
    if (keys.empty() || std::isnan(time)) return fallback;
    if (time <= keys.front().time) return keys.front().value;
    if (time >= keys.back().time) return keys.back().value;
    const auto next = std::upper_bound(keys.begin(), keys.end(), time,
        [](float value, const HermiteKey2D& key) { return value < key.time; });
    const auto& right = *next;
    const auto& left = *(next - 1);
    const float duration = right.time - left.time;
    if (duration <= 0) return right.value;
    // Infinite tangents encode a stepped segment. The exact right-hand key
    // still returns its own value through the upper-bound search above.
    if (!std::isfinite(left.outSlope) || !std::isfinite(right.inSlope)) return left.value;
    const float t = (time - left.time) / duration;
    const float t2 = t * t, t3 = t2 * t;
    return (2*t3 - 3*t2 + 1)*left.value
         + (t3 - 2*t2 + t)*duration*left.outSlope
         + (-2*t3 + 3*t2)*right.value
         + (t3 - t2)*duration*right.inSlope;
}

inline float SampleMinMaxCurve(const MinMaxCurve2D& curve, float time, float stableRandom) {
    const float random = ParticleCurveDetail::Unit(stableRandom);
    switch (curve.mode) {
    case 1:
        return curve.scalar * EvalHermiteCurve(curve.maxCurve, time, 1);
    case 2:
        return curve.scalar * glm::mix(EvalHermiteCurve(curve.minCurve, time, 0),
                                      EvalHermiteCurve(curve.maxCurve, time, 1), random);
    case 3: {
        const float minimum = curve.minCurve.keys.empty() ? 0 : curve.minCurve.keys.front().value;
        const float maximum = curve.maxCurve.keys.empty() ? 1 : curve.maxCurve.keys.front().value;
        return curve.scalar * glm::mix(minimum, maximum, random);
    }
    default:
        return curve.scalar;
    }
}

struct ColorKey2D {
    float time = 0;
    glm::vec3 color{1};
};
struct AlphaKey2D {
    float time = 0, alpha = 1;
};
struct Gradient2D {
    // Color and opacity have independent authored key times.
    std::vector<ColorKey2D> colors;
    std::vector<AlphaKey2D> alphas;
};
struct MinMaxGradient2D {
    // 0: color, 1: gradient, 2: two colors, 3: two gradients,
    // 4: random color sampled along maxGradient.
    int mode = 0;
    glm::vec4 minColor{1}, maxColor{1};
    Gradient2D minGradient, maxGradient;
};

inline glm::vec4 SampleGradient(const Gradient2D& gradient, float time) {
    const float t = ParticleCurveDetail::Unit(time);
    glm::vec3 color(1);
    float alpha = 1;
    const auto& colors = gradient.colors;
    if (!colors.empty()) {
        color = colors.front().color;
        for (std::size_t i = 1; i < colors.size(); ++i) {
            if (t < colors[i].time) {
                const float length = colors[i].time - colors[i-1].time;
                const float fraction = length > 0 ? ParticleCurveDetail::Unit((t-colors[i-1].time)/length) : 1;
                color = glm::mix(colors[i-1].color, colors[i].color, fraction);
                break;
            }
            color = colors[i].color;
        }
    }
    const auto& alphas = gradient.alphas;
    if (!alphas.empty()) {
        alpha = alphas.front().alpha;
        for (std::size_t i = 1; i < alphas.size(); ++i) {
            if (t < alphas[i].time) {
                const float length = alphas[i].time - alphas[i-1].time;
                const float fraction = length > 0 ? ParticleCurveDetail::Unit((t-alphas[i-1].time)/length) : 1;
                alpha = glm::mix(alphas[i-1].alpha, alphas[i].alpha, fraction);
                break;
            }
            alpha = alphas[i].alpha;
        }
    }
    return {color, alpha};
}

inline glm::vec4 SampleMinMaxGradient(const MinMaxGradient2D& gradient, float time,
                                     float stableRandom) {
    const float random = ParticleCurveDetail::Unit(stableRandom);
    switch (gradient.mode) {
    case 1: return SampleGradient(gradient.maxGradient, time);
    case 2: return glm::mix(gradient.minColor, gradient.maxColor, random);
    case 3: return glm::mix(SampleGradient(gradient.minGradient, time),
                           SampleGradient(gradient.maxGradient, time), random);
    case 4: return SampleGradient(gradient.maxGradient, random);
    default: return gradient.maxColor;
    }
}

} // namespace Gameplay2D
