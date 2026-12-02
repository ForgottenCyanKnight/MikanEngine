#pragma once
#include "Platform/Export.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
struct SDL_IOStream;
struct SDL_PathInfo;

namespace Core::AssetIO {
// One virtual root covers a standalone bundle (desktop) or APK assets (Android).
// Mount authenticates the encrypted index before publishing any file names.
MIKAN_API bool Mount(const std::string& archive, const std::string& root,
                     const std::array<uint8_t, 16>& key, bool requireEncryption);
MIKAN_API bool MountDefault(const std::string& root);
MIKAN_API void Unmount();
MIKAN_API SDL_IOStream* OpenFile(const char* path, const char* mode);
MIKAN_API void* LoadFile(const char* path, size_t* size);
MIKAN_API bool GetPathInfo(const char* path, SDL_PathInfo* info);
MIKAN_API bool IsPacked(const std::string& path);
struct Stats {
    uint64_t opens = 0, blocks = 0, decryptedBytes = 0, decryptNanoseconds = 0;
    uint64_t authenticationFailures = 0, indexNanoseconds = 0;
};
MIKAN_API Stats GetStats();
}
