#include "Core/AssetIO.h"
// AudioManager.cpp - 音频管理器(miniaudio 版)
// 单头文件库集成: 本文件是唯一包含 miniaudio 实现(MINIAUDIO_IMPLEMENTATION)的编译单元。
// 接口与 SDL3 版兼容; 能力升级: WAV/MP3/OGG/FLAC 解码、多实例、重播、音量、循环。
// 后端: WASAPI(Windows 默认); 禁用 DSound/WinMM 减少链接依赖(仅需 ole32)。
// OGG/Vorbis: stb_vorbis 实现由独立 C 编译单元 src/StbVorbis.c 提供(其 alloc 成员与
// C++ 关键字冲突, 不能按 C++ 编译实现); 本文件只以 STB_VORBIS_HEADER_ONLY 取声明,
// 并定义 STB_VORBIS_INCLUDE_STB_VORBIS_H 让 miniaudio 启用 Vorbis 后端(MA_HAS_VORBIS)。
#define STB_VORBIS_HEADER_ONLY
#include "Core/Log.h"
#include "Core/LogStream.h"
#include "stb/stb_vorbis.c"
#ifndef STB_VORBIS_INCLUDE_STB_VORBIS_H
#define STB_VORBIS_INCLUDE_STB_VORBIS_H
#endif
#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DSOUND
#define MA_NO_WINMM
#include "miniaudio/miniaudio.h"

#include "AudioManager.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <cmath>
#include "json.hpp"

// SDL's Android IO layer opens packaged assets as well as normal files. A
// relative APK asset path is not a stdio filesystem path; use this VFS for both
// decoded effects and streamed music so FLAC seeks stay inside the APK asset.
// The opt-in define also permits host tests with a virtual SDL asset stream.
#include <SDL3/SDL_iostream.h>
#include <atomic>
namespace {
struct AudioSdlVfs {
    ma_vfs_callbacks callbacks{}; // miniaudio requires this to be the first member.
    std::atomic<uint64_t> opens{0}, reads{0}, seeks{0}, bytesRead{0};

    AudioSdlVfs() {
        callbacks.onOpen = [](ma_vfs* vfs, const char* path, ma_uint32 mode, ma_vfs_file* file) -> ma_result {
            if (!file || !path) return MA_INVALID_ARGS;
            *file = nullptr;
            if ((mode & MA_OPEN_MODE_WRITE) != 0 || (mode & MA_OPEN_MODE_READ) == 0) return MA_ACCESS_DENIED;
            auto* stream = Core::AssetIO::OpenFile(path, "rb");
            if (!stream) return MA_DOES_NOT_EXIST;
            *file = stream;
            static_cast<AudioSdlVfs*>(vfs)->opens.fetch_add(1, std::memory_order_relaxed);
            return MA_SUCCESS;
        };
        callbacks.onClose = [](ma_vfs*, ma_vfs_file file) -> ma_result {
            return file && SDL_CloseIO(static_cast<SDL_IOStream*>(file)) ? MA_SUCCESS : MA_IO_ERROR;
        };
        callbacks.onRead = [](ma_vfs* vfs, ma_vfs_file file, void* output, size_t size, size_t* read) -> ma_result {
            if (read) *read = 0;
            if (!file || (!output && size)) return MA_INVALID_ARGS;
            if (!size) return MA_SUCCESS;
            auto* stream = static_cast<SDL_IOStream*>(file);
            const size_t count = SDL_ReadIO(stream, output, size);
            if (read) *read = count;
            auto* state = static_cast<AudioSdlVfs*>(vfs);
            state->reads.fetch_add(1, std::memory_order_relaxed);
            state->bytesRead.fetch_add(count, std::memory_order_relaxed);
            if (count) return MA_SUCCESS;
            return SDL_GetIOStatus(stream) == SDL_IO_STATUS_EOF ? MA_AT_END : MA_IO_ERROR;
        };
        callbacks.onWrite = [](ma_vfs*, ma_vfs_file, const void*, size_t, size_t* written) -> ma_result {
            if (written) *written = 0;
            return MA_ACCESS_DENIED;
        };
        callbacks.onSeek = [](ma_vfs* vfs, ma_vfs_file file, ma_int64 offset, ma_seek_origin origin) -> ma_result {
            if (!file) return MA_INVALID_ARGS;
            SDL_IOWhence whence;
            switch (origin) {
                case ma_seek_origin_start: whence = SDL_IO_SEEK_SET; break;
                case ma_seek_origin_current: whence = SDL_IO_SEEK_CUR; break;
                case ma_seek_origin_end: whence = SDL_IO_SEEK_END; break;
                default: return MA_INVALID_ARGS;
            }
            static_cast<AudioSdlVfs*>(vfs)->seeks.fetch_add(1, std::memory_order_relaxed);
            return SDL_SeekIO(static_cast<SDL_IOStream*>(file), offset, whence) >= 0 ? MA_SUCCESS : MA_BAD_SEEK;
        };
        callbacks.onTell = [](ma_vfs*, ma_vfs_file file, ma_int64* cursor) -> ma_result {
            if (!file || !cursor) return MA_INVALID_ARGS;
            const auto position = SDL_TellIO(static_cast<SDL_IOStream*>(file));
            if (position < 0) return MA_IO_ERROR;
            *cursor = position;
            return MA_SUCCESS;
        };
        callbacks.onInfo = [](ma_vfs*, ma_vfs_file file, ma_file_info* info) -> ma_result {
            if (!file || !info) return MA_INVALID_ARGS;
            const auto size = SDL_GetIOSize(static_cast<SDL_IOStream*>(file));
            if (size < 0) return MA_IO_ERROR;
            info->sizeInBytes = ma_uint64(size);
            return MA_SUCCESS;
        };
    }
};
}

namespace {
double CookedAudioDuration(const std::string& path) {
    // stb_vorbis push decoding (used by miniaudio's VFS) cannot report length.
    // Read tiny importer metadata instead of scanning/decoding an entire BGM.
    std::string text;
    if (auto* file = Core::AssetIO::OpenFile(path.c_str(), "rb")) {
        const auto size = SDL_GetIOSize(file);
        if (size > 0 && size <= 4096) {
            text.resize(static_cast<size_t>(size));
            if (SDL_ReadIO(file, text.data(), text.size()) != text.size()) text.clear();
        }
        SDL_CloseIO(file);
    }
    const auto metadata = nlohmann::json::parse(text, nullptr, false);
    if (!metadata.is_object() || !metadata.contains("version") || metadata["version"] != 1 ||
        !metadata.contains("durationSeconds") || !metadata["durationSeconds"].is_number()) return 0;
    const double duration = metadata["durationSeconds"].get<double>();
    return std::isfinite(duration) && duration > 0 ? duration : 0;
}
}

AudioManager* AudioManager::instance = nullptr;

AudioManager::AudioManager() = default;

AudioManager::~AudioManager() {
    Shutdown();
}

AudioManager& AudioManager::GetInstance() {
    if (!instance) {
        instance = new AudioManager();
    }
    return *instance;
}

void AudioManager::DestroyInstance() {
    delete instance;
    instance = nullptr;
}

bool AudioManager::Initialize() {
    return InitializeInternal(false, 0, 0);
}

bool AudioManager::InitializeOffline(uint32_t sampleRate, uint32_t channels) {
    if (!sampleRate || !channels) return false;
    return InitializeInternal(true, sampleRate, channels);
}

bool AudioManager::InitializeInternal(bool offline, uint32_t sampleRate, uint32_t channels) {
    if (m_engine) {
        return m_offline == offline && (!offline ||
            (ma_engine_get_sample_rate(m_engine) == sampleRate && ma_engine_get_channels(m_engine) == channels));
    }
    m_engine = new ma_engine;
    ma_engine_config cfg = ma_engine_config_init();
    m_resourceVfs = new AudioSdlVfs;
    cfg.pResourceManagerVFS = static_cast<ma_vfs*>(m_resourceVfs);
    if (offline) {
        cfg.noDevice = MA_TRUE;
        cfg.sampleRate = sampleRate;
        cfg.channels = channels;
        // Offline export can run much faster than a device callback. Process
        // stream decoder jobs synchronously so output does not depend on a
        // background I/O thread keeping up with accelerated simulation time.
        m_offlineResources = new ma_resource_manager;
        auto resources = ma_resource_manager_config_init();
        resources.decodedFormat = ma_format_f32;
        resources.decodedSampleRate = sampleRate;
        resources.jobThreadCount = 0;
        resources.flags = MA_RESOURCE_MANAGER_FLAG_NO_THREADING;
        resources.pVFS = cfg.pResourceManagerVFS;
        if (ma_resource_manager_init(&resources, m_offlineResources) != MA_SUCCESS) {
            delete m_offlineResources;
            m_offlineResources = nullptr;
            delete m_engine;
            m_engine = nullptr;
            delete static_cast<AudioSdlVfs*>(m_resourceVfs);
            m_resourceVfs = nullptr;
            return false;
        }
        cfg.pResourceManager = m_offlineResources;
    }
    // 默认输出设备 + 44100Hz; 全部解码/播放由 miniaudio 内部线程管理
    if (ma_engine_init(&cfg, m_engine) != MA_SUCCESS) {
        if (m_offlineResources) {
            ma_resource_manager_uninit(m_offlineResources);
            delete m_offlineResources;
            m_offlineResources = nullptr;
        }
        delete m_engine;
        m_engine = nullptr;
        delete static_cast<AudioSdlVfs*>(m_resourceVfs);
        m_resourceVfs = nullptr;
        LOGSTREAM(Error) << "miniaudio engine init failed";
        return false;
    }
    m_offline = offline;
    m_suspended = false;
    LOGSTREAM(Info) << "Audio manager initialized (miniaudio " << ma_version_string()
                    << (offline ? ", explicit offline mixing)" : ", device output)");
    return true;
}

bool AudioManager::ReadMixedFrames(float* output, uint64_t frameCount) {
    if (!m_engine || !m_offline || !output || !frameCount) return false;
    if (m_suspended) {
        std::fill_n(output, size_t(frameCount) * GetChannels(), 0.f);
        return true;
    }
    ma_uint64 framesRead = 0;
    if (m_offlineResources)
        while (ma_resource_manager_process_next_job(m_offlineResources) == MA_SUCCESS) {}
    return ma_engine_read_pcm_frames(m_engine, output, frameCount, &framesRead) == MA_SUCCESS &&
           framesRead == frameCount;
}

uint32_t AudioManager::GetSampleRate() const {
    return m_engine ? ma_engine_get_sample_rate(m_engine) : 0;
}

uint32_t AudioManager::GetChannels() const {
    return m_engine ? ma_engine_get_channels(m_engine) : 0;
}

bool AudioManager::SetSuspended(bool suspended) {
    if (!m_engine) return false;
    if (m_suspended == suspended) return true;
    if (!m_offline) {
        const auto result = suspended ? ma_engine_stop(m_engine) : ma_engine_start(m_engine);
        if (result != MA_SUCCESS) return false;
    }
    m_suspended = suspended;
    return true;
}

void AudioManager::Shutdown() {
    if (!m_engine) {
        return;
    }
    for (auto& pair : m_audio) {
        for (ma_sound* s : pair.second.slots) {
            if (s) {
                ma_sound_stop(s);
                ma_sound_uninit(s);
                delete s;
            }
        }
    }
    m_audio.clear();
    ma_engine_uninit(m_engine);
    if (m_offlineResources) {
        ma_resource_manager_uninit(m_offlineResources);
        delete m_offlineResources;
        m_offlineResources = nullptr;
    }
    delete m_engine;
    m_engine = nullptr;
    delete static_cast<AudioSdlVfs*>(m_resourceVfs);
    m_resourceVfs = nullptr;
    m_offline = false;
    m_suspended = false;
    LOGSTREAM(Info) << "Audio manager shutdown (miniaudio)";
}

bool AudioManager::LoadAudio(const std::string& name, const std::string& filePath) {
    return LoadInternal(name, filePath, kSlotsPerAudio, false);
}

bool AudioManager::LoadMusic(const std::string& name, const std::string& filePath) {
    return LoadInternal(name, filePath, 1, true);
}

bool AudioManager::UnloadAudio(const std::string& name) {
    auto found = m_audio.find(name);
    if (found == m_audio.end()) return false;
    for (auto* sound : found->second.slots) {
        if (!sound) continue;
        ma_sound_stop(sound);
        ma_sound_uninit(sound);
        delete sound;
    }
    m_audio.erase(found);
    return true;
}

bool AudioManager::LoadInternal(const std::string& name, const std::string& filePath,
                                size_t voiceCount, bool streaming) {
    if (!m_engine) {
        LOGSTREAM(Warn) << "Audio manager not initialized";
        return false;
    }

    UnloadAudio(name);

    // Preserve scene/script logical paths while packages contain only the cooked
    // payload. Header detection selects Vorbis/FLAC/ADPCM; no codec DLL is needed.
    std::string playbackPath = filePath;
    const std::string cookedPath = filePath + ".mkaudio";
    if (auto* cooked = Core::AssetIO::OpenFile(cookedPath.c_str(), "rb")) {
        SDL_CloseIO(cooked);
        playbackPath = cookedPath;
    }

    // 音效保留多个独立播放游标，底层可共享同路径解码缓存。
    // 音乐仅创建一个流式游标，不预解整段音轨到 PCM 内存。
    AudioEntry entry;
    entry.streaming = streaming;
    if (playbackPath == cookedPath) entry.importedLengthSeconds = CookedAudioDuration(cookedPath + ".json");
    entry.slots.resize(voiceCount, nullptr);
    entry.pausedSlots.resize(voiceCount, false);
    for (size_t i = 0; i < voiceCount; ++i) {
        ma_sound* s = new ma_sound;
        const ma_uint32 flags = streaming ? MA_SOUND_FLAG_STREAM : MA_SOUND_FLAG_DECODE;
        ma_result res = ma_sound_init_from_file(m_engine, playbackPath.c_str(), flags, nullptr, nullptr, s);
        if (res != MA_SUCCESS) {
            LOGSTREAM(Error) << "Failed to load audio: " << name << " (" << playbackPath
                      << ") err=" << ma_result_description(res);
            delete s;
            for (auto* loaded : entry.slots) {
                if (!loaded) continue;
                ma_sound_uninit(loaded);
                delete loaded;
            }
            return false;
        }
        entry.slots[i] = s;
    }
    m_audio[name] = std::move(entry);
    LOGSTREAM(Info) << "Loaded audio: " << name << " (" << playbackPath << ", " << voiceCount
                    << (streaming ? " streamed voice)" : " decoded instances)");
    return true;
}

bool AudioManager::PlayAudio(const std::string& name, float volume, bool loop) {
    if (!m_engine) {
        LOGSTREAM(Warn) << "Audio manager not initialized";
        return false;
    }
    auto it = m_audio.find(name);
    if (it == m_audio.end()) {
        LOGSTREAM(Error) << "Audio not found: " << name;
        return false;
    }
    AudioEntry& entry = it->second;
    if (entry.slots.empty()) return false;

    // 多实例: round-robin 找空闲槽(未在播放); 全忙则替换游标指向的下一个
    ma_sound* chosen = nullptr;
    size_t chosenIndex = 0;
    for (size_t i = 0; i < entry.slots.size(); ++i) {
        size_t idx = (entry.nextSlot + i) % entry.slots.size();
        ma_sound* s = entry.slots[idx];
        if (s && !ma_sound_is_playing(s) && !entry.pausedSlots[idx]) {
            chosen = s;
            chosenIndex = idx;
            entry.nextSlot = (idx + 1) % entry.slots.size();
            break;
        }
    }
    if (!chosen) {
        chosenIndex = entry.nextSlot;
        chosen = entry.slots[entry.nextSlot];
        entry.nextSlot = (entry.nextSlot + 1) % entry.slots.size();
    }

    const float gain = (volume >= 0.0f && volume <= 1.0f) ? volume : entry.defaultGain;
    ma_sound_seek_to_pcm_frame(chosen, 0); // 重播: 回到开头
    ma_sound_set_volume(chosen, gain);
    ma_sound_set_looping(chosen, loop);
    if (entry.paused) {
        entry.pausedSlots[chosenIndex] = true;
        return true;
    }
    return ma_sound_start(chosen) == MA_SUCCESS;
}

void AudioManager::StopAudio(const std::string& name) {
    auto it = m_audio.find(name);
    if (it == m_audio.end()) return;
    for (ma_sound* s : it->second.slots) {
        if (s) ma_sound_stop(s);
    }
    std::fill(it->second.pausedSlots.begin(), it->second.pausedSlots.end(), false);
}

bool AudioManager::SetPaused(const std::string& name, bool paused) {
    const auto found = m_audio.find(name);
    if (found == m_audio.end()) return false;
    auto& entry = found->second;
    if (entry.paused == paused) return true;
    bool success = true;
    for (size_t i = 0; i < entry.slots.size(); ++i) {
        auto* sound = entry.slots[i];
        if (!sound) continue;
        if (paused) {
            entry.pausedSlots[i] = ma_sound_is_playing(sound) != 0;
            if (entry.pausedSlots[i]) success = ma_sound_stop(sound) == MA_SUCCESS && success;
        } else {
            if (entry.pausedSlots[i]) success = ma_sound_start(sound) == MA_SUCCESS && success;
            entry.pausedSlots[i] = false;
        }
    }
    entry.paused = paused;
    return success;
}

void AudioManager::StopAll() {
    for (auto& pair : m_audio) {
        for (ma_sound* s : pair.second.slots) {
            if (s) ma_sound_stop(s);
        }
        std::fill(pair.second.pausedSlots.begin(), pair.second.pausedSlots.end(), false);
    }
}

bool AudioManager::SetVolume(const std::string& name, float volume) {
    auto it = m_audio.find(name);
    if (it == m_audio.end()) return false;
    const float gain = (volume >= 0.0f && volume <= 1.0f) ? volume : 1.0f;
    it->second.defaultGain = gain;
    for (ma_sound* s : it->second.slots) {
        if (s) ma_sound_set_volume(s, gain);
    }
    return true;
}

bool AudioManager::IsPlaying(const std::string& name) {
    auto it = m_audio.find(name);
    if (it == m_audio.end()) return false;
    for (ma_sound* s : it->second.slots) {
        if (s && ma_sound_is_playing(s)) return true;
    }
    return false;
}

AudioManager::PlaybackState AudioManager::GetPlaybackState(const std::string& name) const {
    PlaybackState state;
    const auto found = m_audio.find(name);
    if (found == m_audio.end()) return state;
    const auto& entry = found->second;
    state.loaded = true;
    state.streaming = entry.streaming;
    state.paused = entry.paused;
    state.voiceCount = entry.slots.size();
    const ma_sound* representative = nullptr;
    for (const auto* sound : entry.slots) {
        if (!sound) continue;
        if (!representative) representative = sound;
        if (ma_sound_is_playing(sound)) {
            ++state.activeVoices;
            representative = sound;
        }
    }
    state.playing = state.activeVoices != 0;
    if (representative) {
        state.looping = ma_sound_is_looping(representative) != 0;
        state.volume = ma_sound_get_volume(representative);
        float cursor = 0, length = 0;
        if (ma_sound_get_cursor_in_seconds(representative, &cursor) == MA_SUCCESS)
            state.cursorSeconds = cursor;
        if (ma_sound_get_length_in_seconds(representative, &length) == MA_SUCCESS)
            state.lengthSeconds = length;
        if (state.lengthSeconds <= 0) state.lengthSeconds = entry.importedLengthSeconds;
        // With an unknown decoder length miniaudio's stream cursor accumulates
        // across loops, although the decoder itself correctly restarts at EOF.
        if (state.looping && state.lengthSeconds > 0 && state.cursorSeconds >= state.lengthSeconds)
            state.cursorSeconds = std::fmod(state.cursorSeconds, state.lengthSeconds);
    }
    return state;
}

AudioManager::IoState AudioManager::GetIoState() const {
    IoState state;
    const auto* vfs = static_cast<const AudioSdlVfs*>(m_resourceVfs);
    if (vfs) {
        state.usesSdlVfs = true;
        state.opens = vfs->opens.load(std::memory_order_relaxed);
        state.reads = vfs->reads.load(std::memory_order_relaxed);
        state.seeks = vfs->seeks.load(std::memory_order_relaxed);
        state.bytesRead = vfs->bytesRead.load(std::memory_order_relaxed);
    }
    return state;
}
