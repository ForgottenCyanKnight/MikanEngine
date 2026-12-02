#include "Core/AudioManager.h"
#include "Core/Log.h"
#include <SDL3/SDL_iostream.h>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

namespace {
std::vector<unsigned char> encoded;
const char* virtualPath = "assets/audio/virtual-fixture.wav";
std::string storedPath;
std::string metadata;
void U16(uint16_t value) { encoded.push_back(uint8_t(value)); encoded.push_back(uint8_t(value >> 8)); }
void U32(uint32_t value) { U16(uint16_t(value)); U16(uint16_t(value >> 16)); }
void Four(const char* value) { encoded.insert(encoded.end(), value, value + 4); }
void MakeWave() {
    constexpr uint32_t rate = 44100, frames = rate / 4;
    Four("RIFF"); U32(36 + frames * 2); Four("WAVE"); Four("fmt "); U32(16);
    U16(1); U16(1); U32(rate); U32(rate * 2); U16(2); U16(16); Four("data"); U32(frames * 2);
    for (uint32_t i = 0; i < frames; ++i)
        U16(uint16_t(int16_t(std::lround(std::sin(double(i) * 440 * 6.283185307179586 / rate) * 12000))));
}
}

// --wrap intercepts only this test's SDL asset opener. The resulting stream is
// a real SDL_IOStream with seek/tell/size; there is no filesystem file at this
// APK-style path, so the old stdio-only decoder would fail this integration test.
extern "C" SDL_IOStream* SDLCALL __wrap_SDL_IOFromFile(const char* path, const char* mode) {
    if (!path || !mode || std::strcmp(mode, "rb")) return nullptr;
    if (storedPath + ".json" == path && !metadata.empty())
        return SDL_IOFromConstMem(metadata.data(), metadata.size());
    if (storedPath != path) return nullptr;
    return SDL_IOFromConstMem(encoded.data(), encoded.size());
}

int main(int argc, char** argv) {
    Core::SetLogFileEnabled(false);
    if (argc > 1) {
        std::ifstream file(argv[1], std::ios::binary);
        assert(file.is_open());
        encoded.assign(std::istreambuf_iterator<char>(file), {});
        virtualPath = "assets/audio/bgm.flac";
    } else MakeWave();
    storedPath = virtualPath;
    if (argc > 1 && std::string(argv[1]).ends_with(".mkaudio")) {
        storedPath += ".mkaudio";
        std::ifstream info(std::string(argv[1]) + ".json");
        metadata.assign(std::istreambuf_iterator<char>(info), {});
    }
    assert(!encoded.empty());
    if (auto* file = std::fopen(virtualPath, "rb")) { std::fclose(file); assert(false && "Fixture path must be virtual"); }

    auto& audio = AudioManager::GetInstance();
    assert(audio.InitializeOffline(44100, 2));
    assert(audio.GetIoState().usesSdlVfs);
    assert(audio.LoadMusic("music", virtualPath));
    if (!metadata.empty()) assert(audio.GetPlaybackState("music").lengthSeconds > 0);
    assert(audio.PlayAudio("music", .6f, true));
    std::vector<float> samples(882 * 2);
    double energy = 0;
    for (int block = 0; block < 150; ++block) {
        assert(audio.ReadMixedFrames(samples.data(), 882));
        for (float value : samples) energy += double(value) * value;
    }
    auto playback = audio.GetPlaybackState("music");
    const auto io = audio.GetIoState();
    const double rms = std::sqrt(energy / (150 * samples.size()));
    assert(playback.playing && playback.looping && playback.streaming);
    assert(playback.activeVoices == 1 && playback.voiceCount == 1);
    assert(io.opens > 0 && io.reads > 0 && io.seeks > 0 && io.bytesRead > 0 && rms > .005);
    if (argc == 1) assert(playback.cursorSeconds < .251); // twelve real loops.
    assert(audio.LoadAudio("effect", virtualPath));
    assert(audio.GetPlaybackState("effect").voiceCount == 4);
    assert(audio.PlayAudio("effect", .6f, false));
    assert(audio.ReadMixedFrames(samples.data(), 882));
    audio.UnloadAudio("music"); audio.UnloadAudio("effect");
    audio.Shutdown(); AudioManager::DestroyInstance();
    std::cout << "Virtual APK path via SDL IO: opens=" << io.opens << " reads=" << io.reads
              << " seeks=" << io.seeks << " bytes=" << io.bytesRead << " RMS=" << rms << '\n';
}
