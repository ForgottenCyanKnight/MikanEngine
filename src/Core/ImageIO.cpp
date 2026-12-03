#include "Core/ImageIO.h"
#include "Core/AssetIO.h"
#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>
#include <webp/decode.h>
#include <array>
#include <cstring>
#include <memory>
#include <new>
#include <vector>
#include <mutex>
#include <unordered_map>

namespace Core::ImageIO {
namespace {
std::mutex memoryMutex;
std::unordered_map<std::string,std::shared_ptr<const std::vector<uint8_t>>> memoryImages;
}
void RegisterMemoryImage(const std::string& path,std::vector<uint8_t> encoded){
    std::lock_guard lock(memoryMutex);memoryImages[path]=std::make_shared<const std::vector<uint8_t>>(std::move(encoded));
}
void ClearMemoryImages(){std::lock_guard lock(memoryMutex);memoryImages.clear();}
SDL_Surface* Load(const char* path) {
    std::shared_ptr<const std::vector<uint8_t>> encodedImage;
    {std::lock_guard lock(memoryMutex);auto found=memoryImages.find(path?path:"");if(found!=memoryImages.end())encodedImage=found->second;}
    std::unique_ptr<SDL_IOStream, decltype(&SDL_CloseIO)> io(encodedImage?
        SDL_IOFromConstMem(encodedImage->data(),encodedImage->size()):AssetIO::OpenFile(path, "rb"), SDL_CloseIO);
    if (!io) return nullptr;
    std::array<unsigned char, 12> header{};
    const auto count = SDL_ReadIO(io.get(), header.data(), header.size());
    if (SDL_GetIOStatus(io.get()) == SDL_IO_STATUS_ERROR) return nullptr;
    const bool webp = count == header.size() &&
        std::memcmp(header.data(), "RIFF", 4) == 0 && std::memcmp(header.data() + 8, "WEBP", 4) == 0;
    if (SDL_SeekIO(io.get(), 0, SDL_IO_SEEK_SET) != 0) return nullptr;
    if (!webp) return IMG_Load_IO(io.release(), true);

    // Bound allocation before parsing untrusted dimensions. Decode directly
    // into the final SDL surface, without a second full-size RGBA buffer.
    constexpr size_t maxBytes = 512u * 1024u * 1024u;
    const Sint64 size = SDL_GetIOSize(io.get());
    if (size < 12 || uint64_t(size) > maxBytes) {
        SDL_SetError("Invalid WebP asset size");
        return nullptr;
    }
    try {
        std::vector<unsigned char> encoded(static_cast<size_t>(size));
        if (SDL_ReadIO(io.get(), encoded.data(), encoded.size()) != encoded.size() ||
            SDL_GetIOStatus(io.get()) == SDL_IO_STATUS_ERROR) return nullptr;
        WebPBitstreamFeatures features{};
        if (WebPGetFeatures(encoded.data(), encoded.size(), &features) != VP8_STATUS_OK ||
            features.has_animation || features.width <= 0 || features.height <= 0 ||
            uint64_t(features.width) * uint64_t(features.height) * 4 > maxBytes) {
            SDL_SetError("Invalid, oversized or animated WebP image");
            return nullptr;
        }
        std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> surface(
            SDL_CreateSurface(features.width, features.height, SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface);
        if (!surface) return nullptr;
        if (!WebPDecodeRGBAInto(encoded.data(), encoded.size(), static_cast<uint8_t*>(surface->pixels),
                                size_t(surface->pitch) * size_t(surface->h), surface->pitch)) {
            SDL_SetError("WebP image decode failed");
            return nullptr;
        }
        return surface.release();
    } catch (const std::bad_alloc&) {
        SDL_SetError("WebP image allocation failed");
        return nullptr;
    }
}
}
