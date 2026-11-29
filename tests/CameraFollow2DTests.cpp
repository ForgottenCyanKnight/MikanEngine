#include "Gameplay2D/CameraFollow2D.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>

namespace {
double SourceFormula(double position, double previous, double target,
                     double smoothness, double dt) {
    const double n = dt / smoothness;
    const double v = (target - previous) / n;
    return target - v + (position - previous + v) * std::exp(-n);
}
void Near(float actual, double expected, double tolerance = 2e-6) {
    assert(std::isfinite(actual));
    assert(std::abs(double(actual) - expected) <= tolerance);
}
}

int main() {
    using Gameplay2D::SmoothCameraApproach;
    // Direct independent source formula covers distinct past position/target,
    // positive/negative directions and the serialized .3-second smoothing.
    for (float dt : {.02f, 1.f / 60.f, .1f})
        for (float smoothing : {.05f, .3f, 1.f})
            for (float target : {-12.f, 0.f, 13.f})
                Near(SmoothCameraApproach(2.f, -1.f, target, smoothing, dt),
                     SourceFormula(2, -1, target, smoothing, dt));

    // The reference passes the previous smoothed position as both history
    // arguments. Its .02/.3 gain is about .0326, not exponential lerp's .0645.
    const float referenceStep = SmoothCameraApproach(0, 0, 10, .3f, .02f);
    assert(referenceStep > .32f && referenceStep < .33f);
    assert(referenceStep < float(10 * (1 - std::exp(-.02 / .3))));

    // A tiny step retains a small finite response instead of catastrophic
    // cancellation between the two 1/n terms in the direct float expression.
    Near(SmoothCameraApproach(0, 0, 10, .3f, 1e-9f),
         10.0 * (1e-9 / .3) * .5, 1e-13);
    Near(SmoothCameraApproach(5, 5, 5, .3f, 1e-9f), 5);

    float position = 0;
    for (int i = 0; i < 600; ++i) {
        const float next = SmoothCameraApproach(position, position, 10, .3f, .02f);
        assert(next >= position && next <= 10);
        position = next;
    }
    Near(position, 10, 2e-5);

    const auto vector = SmoothCameraApproach({2, -3}, {1, -1}, {10, -12}, {.3f, .6f}, .02f);
    Near(vector.x, SourceFormula(2, 1, 10, .3f, .02f));
    Near(vector.y, SourceFormula(-3, -1, -12, .6f, .02f));
    assert(SmoothCameraApproach(2, 1, 10, .3f, 0) == 2);
    assert(SmoothCameraApproach(2, 1, 10, .3f, -.1f) == 2);
    assert(SmoothCameraApproach(2, 1, 10, 0, .02f) == 10);
    assert(SmoothCameraApproach(2, 1, 10, -.3f, .02f) == 10);
    assert(SmoothCameraApproach(2, 1, std::numeric_limits<float>::quiet_NaN(), .3f, .02f) == 2);
    std::cout << "Source camera filter, small steps, history, vector axes and convergence passed\n";
}
