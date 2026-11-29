#include "Core/AudioManager.h"
#include "Core/Log.h"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

namespace {
void U16(std::ostream& stream, uint16_t value) {
    const char bytes[2] = {char(value), char(value >> 8)};
    stream.write(bytes, 2);
}
void U32(std::ostream& stream, uint32_t value) {
    const char bytes[4] = {char(value), char(value >> 8), char(value >> 16), char(value >> 24)};
    stream.write(bytes, 4);
}
void WriteTone(const std::filesystem::path& path) {
    constexpr uint32_t rate = 44100, frames = rate / 4;
    std::ofstream file(path, std::ios::binary);
    file.write("RIFF", 4); U32(file, 36 + frames * 2);
    file.write("WAVEfmt ", 8); U32(file, 16); U16(file, 1); U16(file, 1);
    U32(file, rate); U32(file, rate * 2); U16(file, 2); U16(file, 16);
    file.write("data", 4); U32(file, frames * 2);
    for (uint32_t i = 0; i < frames; ++i)
        U16(file, uint16_t(int16_t(std::lround(std::sin(double(i) * 440 * 6.283185307179586 / rate) * 12000))));
}
}

int main() {
    Core::SetLogFileEnabled(false);
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto path = std::filesystem::temp_directory_path() /
        ("mikan-audio-music-test-" + std::to_string(stamp) + ".wav");
    WriteTone(path);
    auto& audio = AudioManager::GetInstance();
    assert(!audio.InitializeOffline(0, 2));
    assert(audio.InitializeOffline(44100, 2));
    assert(audio.IsOffline() && audio.GetSampleRate() == 44100 && audio.GetChannels() == 2);
    assert(audio.LoadMusic("music", path.string()));
    auto state = audio.GetPlaybackState("music");
    assert(state.loaded && state.streaming && state.voiceCount == 1 && state.activeVoices == 0);
    assert(std::abs(state.lengthSeconds - .25) < 1e-3);
    assert(audio.PlayAudio("music", .6f, true));

    std::vector<float> buffer(1024 * 2);
    double energy = 0;
    // More than twice the source duration proves the one-voice loop stays alive.
    for (int block = 0; block < 32; ++block) {
        assert(audio.ReadMixedFrames(buffer.data(), 1024));
        for (float value : buffer) energy += double(value) * value;
    }
    state = audio.GetPlaybackState("music");
    assert(state.playing && state.looping && state.activeVoices == 1 && state.voiceCount == 1);
    assert(state.cursorSeconds >= 0 && state.cursorSeconds < .251);
    assert(std::sqrt(energy / (32 * buffer.size())) > .03);

    // Repeated play on a music entry can seek/restart but never allocate overlap.
    for (int i = 0; i < 12; ++i) assert(audio.PlayAudio("music", .6f, true));
    assert(audio.GetPlaybackState("music").activeVoices == 1);
    assert(audio.ReadMixedFrames(buffer.data(), 1024));
    const auto before = audio.GetPlaybackState("music").cursorSeconds;
    assert(audio.SetSuspended(true));
    assert(audio.ReadMixedFrames(buffer.data(), 1024));
    assert(std::all_of(buffer.begin(), buffer.end(), [](float value) { return value == 0; }));
    assert(audio.GetPlaybackState("music").cursorSeconds == before);
    assert(audio.SetSuspended(false));
    assert(audio.ReadMixedFrames(buffer.data(), 1024));
    assert(audio.GetPlaybackState("music").cursorSeconds > before);

    assert(audio.LoadAudio("effect", path.string()));
    assert(audio.GetPlaybackState("effect").voiceCount == 4);
    assert(!audio.GetPlaybackState("effect").streaming);
    assert(audio.PlayAudio("effect", 1, false));
    audio.StopAudio("effect");
    assert(audio.GetPlaybackState("effect").activeVoices == 0);
    assert(audio.UnloadAudio("music"));
    assert(!audio.GetPlaybackState("music").loaded);
    assert(!audio.UnloadAudio("music"));
    assert(!audio.LoadMusic("missing", path.string() + ".missing"));
    assert(!audio.GetPlaybackState("missing").loaded);
    audio.Shutdown();
    assert(audio.GetChannels() == 0 && !audio.IsOffline());
    std::filesystem::remove(path);
    AudioManager::DestroyInstance();
    std::cout << "Single-voice streaming, actual offline PCM, looping, suspension and cleanup passed\n";
}
