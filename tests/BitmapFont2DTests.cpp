#include "UI/BitmapFont2D.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>

namespace {
void Near(glm::vec2 actual, glm::vec2 expected) {
    assert(glm::length(actual - expected) < 1e-5f);
}
}

int main() {
    UI::BitmapFont2D font;
    font.pixelSize = 10;
    font.ascent = 8;
    font.lineHeight = 12;
    font.missingAdvance = 3;
    font.glyphs[U'A'] = {{6, 7}, {1, -7}, {.1f, .2f}, {.3f, .4f}, 7};
    font.glyphs[U'B'] = {{5, 7}, {0, -7}, {.5f, .6f}, {.7f, .8f}, 6};
    font.glyphs[U' '] = {{0, 0}, {0, 0}, {0, 0}, {0, 0}, 4};

    // Advance includes spaces; glyph bearings must not change text alignment.
    Near(font.Measure(U"A B", 20), {34, 24});
    const auto centered = font.Layout(U"AB", {10, 20}, {33, 20}, 10, {.5f, .5f});
    assert(centered.size() == 2);
    Near(centered[0].position, {21, 25});
    Near(centered[1].position, {27, 25});
    Near(centered[0].size, {6, 7});
    Near(centered[0].uv0, {.1f, .2f});
    Near(centered[0].uv1, {.3f, .4f});

    // Each line aligns independently and shares the font's baseline spacing.
    const auto lines = font.Layout(U"A\nB", {0, 0}, {20, 40}, 10, {1, 0});
    assert(lines.size() == 2);
    Near(font.Measure(U"A\nB", 10), {7, 24});
    Near(lines[0].position, {14, 1});
    Near(lines[1].position, {14, 13});

    // Missing glyphs keep spacing; spaces/CR must not create drawable quads.
    const auto missing = font.Layout(U"A?\r B", {0, 0}, {20, 12}, 10);
    assert(missing.size() == 2);
    Near(font.Measure(U"A?\r B", 10), {20, 12});
    Near(missing[1].position, {14, 1});
    Near(font.Measure(U"A\n", 10), {7, 24});

    assert(font.FitSize(U"AB", {26, 24}, 4, 30) == 20);
    assert(font.FitSize(U"AB", {1, 1}, 5, 20) == 5);
    assert(font.FitSize(U"", {0, 0}, 5, 20) == 20);
    assert(font.Layout(U"AB", {0, 0}, {20, 20}, 0).empty());
    assert(font.Layout(U"AB", {0, 0}, {20, 20},
                       std::numeric_limits<float>::infinity()).empty());
    Near(font.Measure(U"", 10), {0, 0});
    font.pixelSize = 0;
    assert(font.Layout(U"AB", {0, 0}, {20, 20}, 10).empty());
    std::cout << "Bitmap font baseline, alignment, spacing, fitting and invalid-size checks passed\n";
}
