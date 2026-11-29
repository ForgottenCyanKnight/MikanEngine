#pragma once
#include <cstdint>

// Tint multiplies the sampled RGBA. Mask replaces sampled RGB with the tint
// while retaining sampled alpha; fully transparent texels remain black/zero.
// Premultiplied blending accepts RGB that is already ready for ONE blending.
// For Mask this also supports hard color flashes whose edge RGB is independent
// of alpha. Existing sprites retain Tint + Alpha.
enum class SpriteColorMode2D : uint8_t { Tint = 0, Mask = 1 };
enum class SpriteBlendMode2D : uint8_t { Alpha = 0, Additive = 1, Premultiplied = 2 };

inline constexpr int SpriteMaterialShaderMode(SpriteColorMode2D colorMode,
                                             SpriteBlendMode2D blendMode) {
    const bool mask = colorMode == SpriteColorMode2D::Mask;
    if (blendMode == SpriteBlendMode2D::Premultiplied) return mask ? 7 : 6;
    if (blendMode == SpriteBlendMode2D::Additive) return mask ? 5 : 2;
    return mask ? 4 : 0;
}
