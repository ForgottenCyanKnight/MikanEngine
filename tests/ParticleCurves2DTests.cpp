#include "Gameplay2D/ParticleCurves2D.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>

namespace {
void Near(float actual, float expected) { assert(std::abs(actual-expected) < 1e-5f); }
void Near(glm::vec4 actual, glm::vec4 expected) { assert(glm::length(actual-expected) < 1e-5f); }
}

int main() {
    using namespace Gameplay2D;
    // A zero-slope ease curve differs from a linear interpolation at 1/4.
    Curve2D ease{{{0, 0, 0, 0}, {1, 1, 0, 0}}};
    Near(EvalHermiteCurve(ease, .25f), .15625f);
    Near(EvalHermiteCurve(ease, -2), 0);
    Near(EvalHermiteCurve(ease, 2), 1);

    // Tangents are units per second, so the segment duration scales them.
    Curve2D ramp{{{2, 3, 2, 2}, {4, 7, 2, 2}}};
    Near(EvalHermiteCurve(ramp, 2.5f), 4);
    Curve2D step{{{0, 3, 0, std::numeric_limits<float>::infinity()}, {1, 7, 0, 0}, {2, 8, 0, 0}}};
    Near(EvalHermiteCurve(step, .999f), 3);
    Near(EvalHermiteCurve(step, 1), 7);
    Near(EvalHermiteCurve({}, .5f, 9), 9);

    MinMaxCurve2D curve;
    curve.scalar = 8;
    curve.minCurve.keys = {{0, .25f, 0, 0}, {1, .25f, 0, 0}};
    curve.maxCurve = ease;
    Near(SampleMinMaxCurve(curve, .25f, .5f), 8);
    curve.mode = 1;
    Near(SampleMinMaxCurve(curve, .25f, .9f), 1.25f);
    curve.mode = 2;
    Near(SampleMinMaxCurve(curve, .25f, .5f), 1.625f);
    curve.mode = 3;
    curve.maxCurve.keys = {{0, 1, 0, 0}, {1, 0, 0, 0}};
    Near(SampleMinMaxCurve(curve, 0, .5f), 5);
    Near(SampleMinMaxCurve(curve, 1, .5f), 5); // Same particle random, independent of age.
    Near(SampleMinMaxCurve(curve, .5f, -1), 2);
    Near(SampleMinMaxCurve(curve, .5f, 2), 8);

    Gradient2D gradient;
    gradient.colors = {{0, {2, 0, 0}}, {1, {0, 0, 2}}}; // HDR values survive.
    gradient.alphas = {{0, 1}, {.5f, 0}, {1, 1}};
    Near(SampleGradient(gradient, .25f), {1.5f, 0, .5f, .5f});
    Near(SampleGradient(gradient, .5f), {1, 0, 1, 0});
    Near(SampleGradient(gradient, -1), {2, 0, 0, 1});
    Near(SampleGradient(gradient, 2), {0, 0, 2, 1});

    MinMaxGradient2D colors;
    colors.minColor = {0, 0, 0, 0};
    colors.maxColor = {1, .5f, .25f, 1};
    Near(SampleMinMaxGradient(colors, .1f, .25f), colors.maxColor);
    colors.mode = 2;
    Near(SampleMinMaxGradient(colors, .9f, .25f), {.25f, .125f, .0625f, .25f});
    colors.maxGradient = gradient;
    colors.mode = 1;
    Near(SampleMinMaxGradient(colors, .25f, .9f), {1.5f, 0, .5f, .5f});
    colors.mode = 4;
    Near(SampleMinMaxGradient(colors, .9f, .25f), {1.5f, 0, .5f, .5f});
    colors.mode = 3;
    colors.minGradient.colors = {{0, {0, 1, 0}}};
    colors.minGradient.alphas = {{0, .5f}};
    Near(SampleMinMaxGradient(colors, .5f, .5f), {.5f, .5f, .5f, .25f});
    std::cout << "Particle Hermite, stepped, min/max and independent gradient checks passed\n";
}
