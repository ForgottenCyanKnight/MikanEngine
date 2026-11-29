#include "Animation/CurveSampler.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
#include <vector>

int main() {
    using Animation::PolynomialSegment;
    using Animation::SamplePolynomialCurve;
    // Real recovered death-hop segments. Both easing and the landing overshoot
    // differ from interpolation between just the key values.
    const std::vector<PolynomialSegment> hop{
        {0, {-36.2666702, 9.06666756, 2.40000010, 0}},
        {.25, {23.7037048, -14.9333324, .133333325, .600000024}},
        {.625, {-2.73066664, 3.41333342, -1.06666672, -.2}},
        {1.25, {0, 0, 0, -.2}},
    };
    assert(std::abs(SamplePolynomialCurve(hop, .125) - .37083334f) < 1e-6f);
    assert(std::abs(SamplePolynomialCurve(hop, .25) - .6f) < 1e-6f);
    assert(SamplePolynomialCurve(hop, .9375) < -.28f);
    assert(std::abs(SamplePolynomialCurve(hop, 4) + .2f) < 1e-6f);
    const std::vector<PolynomialSegment> stepped{{0, {0, 0, 0, 1}}, {0, {0, 0, 0, 2}}, {1, {0, 0, 0, 3}}};
    assert(SamplePolynomialCurve(stepped, 0) == 2);
    assert(SamplePolynomialCurve(stepped, .99) == 2);
    assert(SamplePolynomialCurve(stepped, 1) == 3);
    assert(SamplePolynomialCurve(stepped, -1, 7) == 7);
    assert(SamplePolynomialCurve({}, 1, 7) == 7);
    assert(SamplePolynomialCurve(hop, std::numeric_limits<double>::quiet_NaN(), 7) == 7);
    std::cout << "Streamed polynomial easing, overshoot, step boundaries and invalid-time checks passed\n";
}
