#pragma once
// Font-independent bitmap glyph layout. Atlas upload, styling and drawing stay
// with the consumer (for example reusable ECS sprites or Renderer2D quads).
// Input is Unicode codepoints. All output coordinates are pixels, Y down;
// bearing is the glyph top-left relative to its baseline origin, also Y down.
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace UI {
struct BitmapGlyph2D {
    glm::vec2 size{0}, bearing{0}, uv0{0}, uv1{0};
    float advance = 0;
};
struct PositionedBitmapGlyph2D {
    uint32_t codepoint = 0;
    glm::vec2 position{0}, size{0}, uv0{0}, uv1{0};
};
struct BitmapFont2D {
    float pixelSize = 0, ascent = 0, lineHeight = 0;
    float missingAdvance = 0;
    std::unordered_map<uint32_t, BitmapGlyph2D> glyphs;

    float Scale(float fontSize) const {
        return std::isfinite(fontSize) && fontSize > 0 &&
               std::isfinite(pixelSize) && pixelSize > 0 ? fontSize / pixelSize : 0;
    }
    glm::vec2 Measure(std::u32string_view text, float fontSize) const {
        const float scale = Scale(fontSize);
        if (text.empty() || scale <= 0) return {0, 0};
        float width = 0, longest = 0; size_t lines = 1;
        for (const auto codepoint : text) {
            if (codepoint == U'\r') continue;
            if (codepoint == U'\n') { longest = std::max(longest, width); width = 0; ++lines; continue; }
            const auto it = glyphs.find(codepoint);
            width += it == glyphs.end() ? missingAdvance : it->second.advance;
        }
        return {std::max(longest, width) * scale, std::max(0.f, lineHeight) * float(lines) * scale};
    }
    // Return the largest whole pixel size in [minimum, maximum] whose advance
    // and line boxes fit. A minimum that cannot fit remains the caller's chosen
    // minimum; clipping/wrapping policies belong to the consumer.
    float FitSize(std::u32string_view text, glm::vec2 bounds, float minimum, float maximum) const {
        if (!std::isfinite(minimum) || !std::isfinite(maximum)) return 0;
        minimum = std::max(0.f, minimum); maximum = std::max(minimum, maximum);
        if (text.empty()) return maximum;
        const auto size = Measure(text, maximum);
        float fraction = 1;
        if (size.x > 0) fraction = std::min(fraction, std::max(0.f, bounds.x) / size.x);
        if (size.y > 0) fraction = std::min(fraction, std::max(0.f, bounds.y) / size.y);
        return std::clamp(std::floor(maximum * fraction + 1e-4f), minimum, maximum);
    }
    std::vector<PositionedBitmapGlyph2D> Layout(std::u32string_view text, glm::vec2 topLeft,
                                              glm::vec2 bounds, float fontSize,
                                              glm::vec2 alignment = {0, 0}) const {
        std::vector<PositionedBitmapGlyph2D> out;
        const float scale = Scale(fontSize);
        if (text.empty() || scale <= 0) return out;
        alignment = glm::clamp(alignment, glm::vec2(0), glm::vec2(1));
        const auto measured = Measure(text, fontSize);
        float baseline = topLeft.y + (bounds.y - measured.y) * alignment.y + ascent * scale;
        size_t begin = 0;
        while (begin <= text.size()) {
            const auto end = text.find(U'\n', begin);
            const auto line = text.substr(begin, end == std::u32string_view::npos ? text.size() - begin : end - begin);
            float pen = topLeft.x + (bounds.x - Measure(line, fontSize).x) * alignment.x;
            for (const auto codepoint : line) {
                if (codepoint == U'\r') continue;
                const auto it = glyphs.find(codepoint);
                if (it == glyphs.end()) { pen += missingAdvance * scale; continue; }
                const auto& glyph = it->second;
                if (glyph.size.x > 0 && glyph.size.y > 0)
                    out.push_back({uint32_t(codepoint), glm::vec2(pen, baseline) + glyph.bearing * scale,
                                   glyph.size * scale, glyph.uv0, glyph.uv1});
                pen += glyph.advance * scale;
            }
            if (end == std::u32string_view::npos) break;
            baseline += lineHeight * scale; begin = end + 1;
        }
        return out;
    }
};
} // namespace UI
