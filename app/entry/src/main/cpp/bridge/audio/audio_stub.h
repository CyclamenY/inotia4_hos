#ifndef INOTIA4_BRIDGE_AUDIO_AUDIO_STUB_H_
#define INOTIA4_BRIDGE_AUDIO_AUDIO_STUB_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace inotia4::bridge::audio {

// Allocates a positive int32 handle without signed-overflow UB, avoiding collisions in `map`.
template <typename MapT>
int32_t AllocateUniquePositiveHandle(int32_t& counter, const MapT& map) {
    auto advance = [](int32_t v) -> int32_t {
        return (v <= 0 || v == std::numeric_limits<int32_t>::max()) ? 1 : (v + 1);
    };
    if (counter <= 0) {
        counter = 1;
    }
    int32_t candidate = counter;
    while (map.find(candidate) != map.end()) {
        candidate = advance(candidate);
    }
    counter = advance(candidate);
    return candidate;
}

using AudioLogCallback = std::function<void(std::string_view message)>;

struct AudioStateSnapshot {
    bool initialized = false;
    bool muted = false;
    bool paused = false;
    bool bgmPlaying = false;
    bool bgmLooping = false;
    float bgmVolume = 1.0f;
    float seVolume = 1.0f;
    std::string currentBgmTrack;
    std::string lastSeTrack;
    uint64_t bgmPlayCount = 0;
    uint64_t sePlayCount = 0;
    int32_t lastSeHandle = 0;
    size_t activeSoundHandles = 0;
    size_t bgmHandleCount = 0;
    size_t seHandleCount = 0;
};

// Abstract audio backend interface shared between silent stub, CSoundManager
// routing, and HarmonyOS audio playback.
class IAudioBackend {
public:
    virtual ~IAudioBackend() = default;

    virtual bool Initialize() = 0;
    virtual void Shutdown() = 0;

    // Handle-based lifecycle matching CSoundManager (resolvedPath is a real sandbox file path).
    virtual int32_t CreateSound(std::string_view resolvedPath, bool isBgm) = 0;
    virtual bool PrepareSound(int32_t handle) = 0;
    virtual bool PlaySound(int32_t handle, bool loop) = 0;
    virtual bool PauseSound(int32_t handle) = 0;
    virtual bool ResumeSound(int32_t handle) = 0;
    virtual bool StopSound(int32_t handle) = 0;
    virtual bool SetSoundVolume(int32_t handle, float volume) = 0;
    virtual bool DestroySound(int32_t handle) = 0;

    virtual bool PlayBgm(std::string_view trackPath, bool loop) = 0;
    virtual void StopBgm() = 0;
    virtual void PauseBgm() = 0;
    virtual void ResumeBgm() = 0;
    virtual void SetBgmVolume(float volume) = 0;

    virtual int32_t PlaySe(std::string_view trackPath, float volume) = 0;
    virtual void StopSe(int32_t handle) = 0;
    virtual void StopAllSe() = 0;
    virtual void SetSeVolume(float volume) = 0;

    virtual void SetMuted(bool muted) = 0;
    virtual void PauseAll() = 0;
    virtual void ResumeAll() = 0;
    virtual void Tick() {}

    virtual AudioStateSnapshot Snapshot() const = 0;
};

// Silent no-op audio backend for host tests and bring-up. Tracks lifecycle, volume, and
// active BGM/SE metadata safely without requiring an audio hardware session.
class SilentAudioBackend final : public IAudioBackend {
public:
    SilentAudioBackend() = default;

    void SetLogCallback(AudioLogCallback callback);

    bool Initialize() override;
    void Shutdown() override;

    int32_t CreateSound(std::string_view resolvedPath, bool isBgm) override;
    bool PrepareSound(int32_t handle) override;
    bool PlaySound(int32_t handle, bool loop) override;
    bool PauseSound(int32_t handle) override;
    bool ResumeSound(int32_t handle) override;
    bool StopSound(int32_t handle) override;
    bool SetSoundVolume(int32_t handle, float volume) override;
    bool DestroySound(int32_t handle) override;

    bool PlayBgm(std::string_view trackPath, bool loop) override;
    void StopBgm() override;
    void PauseBgm() override;
    void ResumeBgm() override;
    void SetBgmVolume(float volume) override;

    int32_t PlaySe(std::string_view trackPath, float volume) override;
    void StopSe(int32_t handle) override;
    void StopAllSe() override;
    void SetSeVolume(float volume) override;

    void SetMuted(bool muted) override;
    void PauseAll() override;
    void ResumeAll() override;

    AudioStateSnapshot Snapshot() const override;

private:
    struct SoundEntry {
        int32_t handle = 0;
        std::string resolvedPath;
        bool isBgm = false;
        bool prepared = false;
        bool playing = false;
        bool paused = false;
        bool loop = false;
        float volume = 1.0f;
    };

    SoundEntry* FindSoundLocked(int32_t handle);
    void RefreshHandleCountsLocked();
    void EmitLog(std::string_view message) const;

    mutable std::mutex mutex_;
    AudioLogCallback logCallback_;
    AudioStateSnapshot state_{};
    int32_t nextSeHandle_ = 1;
    int32_t nextSoundHandle_ = 1;
    int32_t activeBgmHandle_ = 0;
    bool bgmPausedBySystem_ = false;
    std::unordered_map<int32_t, SoundEntry> sounds_;
};

} // namespace inotia4::bridge::audio

#endif // INOTIA4_BRIDGE_AUDIO_AUDIO_STUB_H_
