#pragma once
#include "Platform/Export.h"
struct SDL_Surface;

namespace Core::ImageIO {
// Content-sniffed image loader over AssetIO, including authenticated packs.
// WebP uses the engine's decoder; other formats retain SDL_image behavior.
// The caller owns the returned surface and destroys it with SDL_DestroySurface.
MIKAN_API SDL_Surface* Load(const char* path);
}
