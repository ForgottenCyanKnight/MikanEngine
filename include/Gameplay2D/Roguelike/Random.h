#pragma once
#include <cstdint>
#include <stdexcept>
namespace Gameplay2D::Roguelike {
inline uint32_t MixSeed(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    return x ^ (x >> 16);
}
inline uint32_t NextStageSeed(uint32_t seed) {
    const auto n = MixSeed(seed + 0x9e3779b9u);
    return n == seed ? seed ^ 0xa511e9b3u : n;
}
enum class Reduction { Unbiased, Modulo };
class RandomStream {
    uint32_t state;
    Reduction reduction;

  public:
    explicit RandomStream(uint32_t seed, Reduction mode = Reduction::Unbiased)
        : state(seed ? seed : 0x91e10da5u), reduction(mode) {}
    uint32_t Next() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }
    uint32_t Bounded(uint32_t count) {
        if (!count)
            throw std::invalid_argument("Empty random domain");
        if (reduction == Reduction::Modulo)
            return Next() % count;
        const auto threshold = uint32_t(0 - count) % count;
        uint32_t n;
        do {
            n = Next();
        } while (n < threshold);
        return n % count;
    }
};
} // namespace Gameplay2D::Roguelike
