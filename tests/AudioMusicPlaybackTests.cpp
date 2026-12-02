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

int main(int argc, char** argv) {
    Core::SetLogFileEnabled(false);
    if (argc > 1) {
        // The package has only the cooked payload; callers still pass the old
        // WAV/FLAC logical path. Exercise actual streaming and decoded SFX.
        const std::filesystem::path logical = argv[1];
        assert(!std::filesystem::exists(logical));
        assert(std::filesystem::exists(logical.string() + ".mkaudio"));
        auto& audio = AudioManager::GetInstance();
        assert(audio.InitializeOffline(44100, 2));
        assert(audio.LoadMusic("cooked", logical.string()));
        const auto initial = audio.GetPlaybackState("cooked");
        assert(initial.streaming && initial.voiceCount == 1 && initial.lengthSeconds > 0);
        if (argc > 2) assert(std::abs(initial.lengthSeconds - std::stod(argv[2])) < .15);
        assert(audio.PlayAudio("cooked", .6f, true));
        std::vector<float> samples(1024 * 2);
        const int blocks = int(std::ceil(initial.lengthSeconds * 44100 * 2 / 1024)) + 4;
        double energy = 0;
        for (int i = 0; i < blocks; ++i) {
            assert(audio.ReadMixedFrames(samples.data(), 1024));
            for (float sample : samples) energy += double(sample) * sample;
        }
        const auto playing = audio.GetPlaybackState("cooked");
        std::cout << "Cooked playback: playing=" << playing.playing << " voices=" << playing.activeVoices
                  << " cursor=" << playing.cursorSeconds << " length=" << initial.lengthSeconds << std::endl;
        assert(playing.playing && playing.activeVoices == 1 && playing.cursorSeconds < initial.lengthSeconds);
        assert(std::sqrt(energy / (blocks * samples.size())) > .005);
        double tailEnergy = 0;
        for (float sample : samples) tailEnergy += double(sample) * sample;
        assert(std::sqrt(tailEnergy / samples.size()) > .005); // Audible after two full loops.
        assert(audio.LoadAudio("effect", logical.string()));
        assert(audio.GetPlaybackState("effect").voiceCount == 4);
        assert(audio.PlayAudio("effect"));
        assert(audio.ReadMixedFrames(samples.data(), 1024));
        audio.Shutdown(); AudioManager::DestroyInstance();
        std::cout << "Cooked logical path: desktop streaming, looping and decoded voices passed\n";
        return 0;
    }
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
    // Entry-local pause must preserve the music cursor while another sound
    // keeps mixing; resuming must not restart or duplicate the streamed voice.
    const auto entryBefore = audio.GetPlaybackState("music").cursorSeconds;
    assert(audio.SetPaused("music", true));
    assert(audio.SetPaused("music", true)); // Idempotence retains the resume mask.
    assert(audio.ReadMixedFrames(buffer.data(), 1024));
    assert(audio.GetPlaybackState("music").paused);
    assert(audio.GetPlaybackState("music").cursorSeconds == entryBefore);
    assert(audio.GetPlaybackState("effect").playing);
    assert(std::any_of(buffer.begin(), buffer.end(), [](float v) { return std::abs(v) > .001f; }));
    assert(audio.SetPaused("music", false));
    assert(audio.GetPlaybackState("music").activeVoices == 1);
    assert(audio.ReadMixedFrames(buffer.data(), 1024));
    assert(audio.GetPlaybackState("music").cursorSeconds > entryBefore);
    assert(audio.SetPaused("music", true));
    audio.StopAudio("music");
    assert(audio.SetPaused("music", false));
    assert(audio.GetPlaybackState("music").activeVoices == 0); // Never revive a stopped track.
    assert(audio.SetPaused("effect", true));
    audio.StopAudio("effect");
    assert(audio.PlayAudio("effect")); // New play during pause waits for resume.
    assert(audio.GetPlaybackState("effect").activeVoices == 0);
    assert(audio.SetPaused("effect", false));
    assert(audio.GetPlaybackState("effect").activeVoices == 1);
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
