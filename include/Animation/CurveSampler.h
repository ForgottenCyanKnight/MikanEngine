#pragma once
#include <array>
#include <cmath>
#include <span>

namespace Animation {
// Streamed animation segments store coefficients in descending power order.
// They preserve overshoot and easing that value-only linear keys would lose.
struct PolynomialSegment {
    double time = 0;
    std::array<double, 4> coefficients{};
};
inline float SamplePolynomialCurve(std::span<const PolynomialSegment> segments,
                                   double time, float fallback = 0) {
    if (!std::isfinite(time)) return fallback;
    const PolynomialSegment* selected = nullptr;
    for (const auto& segment : segments) {
        if (segment.time > time) break;
        selected = &segment;
    }
    if (!selected) return fallback;
    const auto& c = selected->coefficients;
    const double delta = time - selected->time;
    const double value = ((c[0] * delta + c[1]) * delta + c[2]) * delta + c[3];
    return std::isfinite(value) ? static_cast<float>(value) : fallback;
}
}
