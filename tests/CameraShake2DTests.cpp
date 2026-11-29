#include "Gameplay2D/CameraShake2D.h"

#include <cassert>
#include <cmath>
#include <iostream>

namespace {
void Near(float actual, float expected, float tolerance = 1e-5f) {
    assert(std::isfinite(actual) && std::abs(actual - expected) < tolerance);
}
}

int main() {
    using namespace Gameplay2D;
    CameraShakePreset2D preset;
    preset.strength = {2, 2}; preset.duration = .3f;
    preset.rotationDegrees = 3; preset.randomness = 0;
    std::mt19937 random(17);
    const auto path = BuildCameraShakePath2D(preset, random);
    assert(path.size() == 11);
    Near(path.front().duration, .3f / 66.f);
    Near(path.back().duration, .05f);
    Near(path.front().offset.x, 2);
    Near(path.front().offset.y, 0);
    Near(path[1].offset.x, -20.f / 11.f);
    Near(path[9].offset.x, -4.f / 11.f);
    Near(path.back().offset.x, 0);
    Near(path.back().rotationRadians, 0);
    Near(path.front().rotationRadians, 3.f * 3.14159265358979323846f / 180.f);
    assert(path[1].rotationRadians < 0 && path[2].rotationRadians > 0);
    float duration = 0;
    int fixedTicks = 0;
    for (const auto& point : path) {
        duration += point.duration;
        fixedTicks += int(std::ceil(point.duration / .02f));
    }
    Near(duration, .3f);
    assert(fixedTicks == 21); // Each coroutine segment consumes a whole tick.

    CameraShake2D shake;
    assert(shake.Start(preset, random));
    shake.Step(.02f);
    Near(shake.TargetOffset().x, 2);
    // Unity SmoothDamp(0,2,smoothness=.1,dt=.02), computed independently.
    Near(shake.Offset().x, .12312317f);
    assert(shake.RotationRadians() > 0 && shake.RotationRadians() < path.front().rotationRadians);
    shake.Step(.02f);
    Near(shake.TargetOffset().x, -20.f / 11.f);

    float maxOffset = 0, maxRotation = 0;
    for (int i = 0; i < 400; ++i) {
        shake.Step(.02f);
        assert(std::isfinite(shake.Offset().x) && std::isfinite(shake.Offset().y));
        maxOffset = std::max(maxOffset, glm::length(shake.Offset()));
        maxRotation = std::max(maxRotation, std::abs(shake.RotationRadians()));
    }
    assert(!shake.Active());
    Near(glm::length(shake.Offset()), 0);
    Near(shake.RotationRadians(), 0);
    assert(maxOffset > 0 && maxOffset < 2.9f && maxRotation > 0);

    // Simultaneous source coroutines add their position targets; rotation is
    // the last source's target, rather than a sum of all source rotations.
    CameraShake2D overlap;
    auto small = preset; small.strength = {1, 1}; small.rotationDegrees = 0;
    assert(overlap.Start(small, random) && overlap.Start(preset, random));
    overlap.Step(.02f);
    Near(overlap.TargetOffset().x, 3);
    Near(overlap.TargetRotationRadians(), path.front().rotationRadians);
    assert(overlap.SourceCount() == 2);
    const auto before = overlap.Offset();
    overlap.Step(0);
    assert(overlap.Offset() == before);
    overlap.Clear();
    assert(!overlap.Active() && overlap.SourceCount() == 0);

    // Explicit seeded presentation RNG yields reproducible source paths.
    auto varied = preset; varied.randomness = .1f;
    std::mt19937 first(42), second(42);
    const auto a = BuildCameraShakePath2D(varied, first);
    const auto b = BuildCameraShakePath2D(varied, second);
    for (size_t i = 0; i < a.size(); ++i) assert(a[i].offset == b[i].offset);
    varied.duration = 0;
    assert(!overlap.Start(varied, random));
    std::cout << "Source shake waypoints, fixed-tick timing, smoothing, rotation, overlap and return-to-rest passed\n";
}
