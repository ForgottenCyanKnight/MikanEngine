#include "Core/ImageIO.h"
#include "Core/AssetIO.h"
#include <SDL3/SDL.h>
#include <array>
#include <fstream>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 3 && argc != 6) return 64;
    if (argc == 6) {
        std::array<uint8_t, 16> key{};
        std::ifstream input(argv[5], std::ios::binary);
        if (!input.read(reinterpret_cast<char*>(key.data()), key.size()) ||
            !Core::AssetIO::Mount(argv[3], argv[4], key, true)) return 2;
    }
    SDL_Surface* source = Core::ImageIO::Load(argv[1]);
    if (!source) { std::cerr << SDL_GetError() << '\n'; return 3; }
    SDL_Surface* rgba = SDL_ConvertSurface(source, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(source);
    if (!rgba) return 4;
    std::ofstream output(argv[2], std::ios::binary);
    const uint32_t dimensions[] = {uint32_t(rgba->w), uint32_t(rgba->h)};
    output.write(reinterpret_cast<const char*>(dimensions), sizeof(dimensions));
    for (int y = 0; y < rgba->h; ++y)
        output.write(static_cast<const char*>(rgba->pixels) + size_t(y) * rgba->pitch, size_t(rgba->w) * 4);
    SDL_DestroySurface(rgba);
    return output ? 0 : 5;
}
