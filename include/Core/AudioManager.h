#ifndef AUDIO_MANAGER_H
#define AUDIO_MANAGER_H
#include "Platform/Export.h"

#include <string>
#include <unordered_map>
#include <vector>
#include <cstdint>

// 音频管理器(miniaudio 版): 接口与 SDL3 版保持兼容, 内部换成 miniaudio(单头文件库)。
// 能力: WAV / MP3 / OGG / FLAC 解码(内置), 每音效多实例池(默认 4, 连发音效可叠加),
//       PlayAudio 重播(seek 回开头), 音量实时生效, loop 无缝循环。
// 播放后端: miniaudio 默认 WASAPI(Windows), 编译实现见 AudioManager.cpp(MA_NO_DSOUND/MA_NO_WINMM)。
// 音效使用内存式解码（同路径资源由 miniaudio 缓存共享），长 BGM 使用 LoadMusic 单声部流式解码。

typedef struct ma_engine ma_engine;
typedef struct ma_sound ma_sound;
typedef struct ma_resource_manager ma_resource_manager;

class MIKAN_API AudioManager {
private:
    struct AudioEntry {
        std::vector<ma_sound*> slots;     // 独立播放游标；解码缓存可由资源管理器共享
        float defaultGain = 1.0f;         // SetVolume 记录的默认增益
        size_t nextSlot = 0;              // round-robin 分配游标
        bool streaming = false;
        bool paused = false;
        std::vector<bool> pausedSlots; // Only resume voices that were active before this entry was paused.
        double importedLengthSeconds = 0; // Cooked metadata for callback Vorbis decoders.
    };

    static AudioManager* instance;
    ma_engine* m_engine = nullptr;
    ma_resource_manager* m_offlineResources = nullptr;
    void* m_resourceVfs = nullptr; // Android SDL_IOStream bridge; outlives resource-manager jobs.
    bool m_offline = false;
    bool m_suspended = false;
    std::unordered_map<std::string, AudioEntry> m_audio;

    static constexpr int kSlotsPerAudio = 4; // 每音效实例数(连发叠加上限)

    AudioManager();
    ~AudioManager();
    bool InitializeInternal(bool offline, uint32_t sampleRate, uint32_t channels);
    bool LoadInternal(const std::string& name, const std::string& filePath,
                      size_t voiceCount, bool streaming);

public:
    static AudioManager& GetInstance();
    static void DestroyInstance();

    bool Initialize();
    // Explicit device-free mixing for audio export/validation. Never an automatic
    // fallback for a failed device; call before loading this engine's sounds.
    bool InitializeOffline(uint32_t sampleRate = 44100, uint32_t channels = 2);
    bool IsOffline() const { return m_engine && m_offline; }
    bool ReadMixedFrames(float* output, uint64_t frameCount);
    uint32_t GetSampleRate() const;
    uint32_t GetChannels() const;
    // Application/device suspension preserves sound cursors. Gameplay pause can
    // keep music running and should not call this API.
    bool SetSuspended(bool suspended);
    bool IsSuspended() const { return m_suspended; }
    void Shutdown();

    // 加载音频(WAV/MP3/OGG/FLAC)并预创建实例池; 同名重载会替换旧音效。
    // 打包音频优先读取 <filePath>.mkaudio，调用方仍使用原始资源路径。
    bool LoadAudio(const std::string& name, const std::string& filePath);
    // Long music keeps one streamed decoder/voice instead of a decoded SFX pool.
    bool LoadMusic(const std::string& name, const std::string& filePath);
    bool UnloadAudio(const std::string& name);
    // 播放: volume 0-1(实时生效), loop=true 无缝循环; 多实例自动分配, 全忙时替换最旧
    bool PlayAudio(const std::string& name, float volume = 1.0f, bool loop = false);
    void StopAudio(const std::string& name); // 停止该音效全部实例
    // Entry-local pause/resume preserves decoder cursors and leaves unrelated
    // editor/project voices running. StopAudio clears pending resume voices.
    bool SetPaused(const std::string& name, bool paused);
    void StopAll();
    bool SetVolume(const std::string& name, float volume); // 即时生效 + 记录为默认
    bool IsPlaying(const std::string& name); // 任一实例正在播放
    struct PlaybackState {
        bool loaded = false, playing = false, looping = false, streaming = false, paused = false;
        size_t voiceCount = 0, activeVoices = 0;
        float volume = 0;
        double cursorSeconds = 0, lengthSeconds = 0;
    };
    PlaybackState GetPlaybackState(const std::string& name) const;
    struct IoState {
        bool usesSdlVfs = false;
        uint64_t opens = 0, reads = 0, seeks = 0, bytesRead = 0;
    };
    IoState GetIoState() const;
};

#endif // AUDIO_MANAGER_H
