#pragma once
#include "Platform/Export.h"
#include <cstdint>
#include <string>
#include <vector>
struct SDL_Surface;

namespace Core::ImageIO {
// Content-sniffed image loader over AssetIO, including authenticated packs.
// WebP uses the engine's decoder; other formats retain SDL_image behavior.
// The caller owns the returned surface and destroys it with SDL_DestroySurface.
MIKAN_API SDL_Surface* Load(const char* path);
// Imported embedded images retain their encoded bytes in memory instead of
// extracting plaintext files into a protected project/APK resource directory.
MIKAN_API void RegisterMemoryImage(const std::string& logicalPath, std::vector<uint8_t> encoded);
MIKAN_API void ClearMemoryImages();
}
