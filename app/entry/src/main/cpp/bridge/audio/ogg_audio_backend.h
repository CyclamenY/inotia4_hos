#ifndef INOTIA4_BRIDGE_AUDIO_OGG_AUDIO_BACKEND_H_
#define INOTIA4_BRIDGE_AUDIO_OGG_AUDIO_BACKEND_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "bridge/audio/audio_stub.h"

namespace inotia4::bridge::audio {

inline constexpr int32_t kMixerSampleRate = 44100;
inline constexpr int32_t kMixerChannels = 2;
inline constexpr size_t kDefaultMaxConcurrentSeVoices = 16;

struct OggAudioBackendOptions {
    size_t maxConcurrentSeVoices = kDefaultMaxConcurrentSeVoices;
};

struct PcmClip;
struct BgmDecoderState;

// Pure C++17 Ogg Vorbis decoder + 44100 Hz stereo PCM software mixer backend.
// Implements IAudioBackend with zero HarmonyOS NDK dependencies so all decoding,
// resampling, caching, voice management, and soft-limiting are host-testable.
class OggAudioBackend final : public IAudioBackend {
public:
    OggAudioBackend();
    explicit OggAudioBackend(OggAudioBackendOptions options);
    ~OggAudioBackend() override;

    OggAudioBackend(const OggAudioBackend&) = delete;
    OggAudioBackend& operator=(const OggAudioBackend&) = delete;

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

    // Pulls `frameCount` stereo 44100 Hz interleaved int16 frames from active BGM + SE voices.
    void RenderFrames(int16_t* outInterleavedStereo, size_t frameCount);
    bool HasActivePlayback() const;
    void SetDuckGain(float gain);
    size_t ActiveSeVoiceCount() const;
    size_t CachedSeClipCount() const;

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
        std::shared_ptr<const std::vector<uint8_t>> encodedBytes;
        std::shared_ptr<const PcmClip> clip;
    };

    struct SeVoice {
        int32_t handle = 0;
        std::shared_ptr<const PcmClip> clip;
        size_t frameCursor = 0;
        float baseVolume = 1.0f;
        float volume = 1.0f;
        bool isHandleBound = true;
        bool loop = false;
        bool paused = false;

        // Mixes up to `chunkFrames` into interleaved stereo `accumStereo`. Returns true if finished.
        bool MixInto(float* accumStereo, size_t chunkFrames, float masterGain);
    };

    SoundEntry* FindSoundLocked(int32_t handle);
    bool EnsureSoundPrepared(int32_t handle, std::shared_ptr<const std::vector<uint8_t>>* outBgmBytes = nullptr);
    void PruneSeCacheLocked();
    void RefreshHandleCountsLocked();
    void RemoveSeVoicesLocked(int32_t handle, bool pausedOnly = false);
    bool HasUnpausedVoiceLocked(int32_t handle) const;
    void StopActiveBgmLocked(bool clearPlayingFlagOnEntries, std::unique_ptr<BgmDecoderState>* outOldStream = nullptr);
    void EnqueueSeVoiceLocked(
        int32_t handle,
        std::shared_ptr<const PcmClip> clip,
        float baseVolume,
        float effectiveVolume,
        bool isHandleBound,
        bool loop);
    void EmitLog(std::string_view message) const;

    OggAudioBackendOptions options_{};
    mutable std::mutex mutex_;
    AudioLogCallback logCallback_;
    AudioStateSnapshot state_{};
    float categoryBgmVolume_ = 1.0f;
    float categorySeVolume_ = 1.0f;
    float duckGain_ = 1.0f;
    int32_t nextSoundHandle_ = 1;
    int32_t activeBgmHandle_ = 0;
    float activeBgmVolume_ = 1.0f;
    bool bgmPausedBySystem_ = false;

    std::unique_ptr<BgmDecoderState> bgmStream_;
    std::unordered_map<int32_t, SoundEntry> sounds_;
    std::unordered_map<std::string, std::weak_ptr<const PcmClip>> seCache_;
    std::vector<SeVoice> seVoices_;
};

} // namespace inotia4::bridge::audio

#endif // INOTIA4_BRIDGE_AUDIO_OGG_AUDIO_BACKEND_H_
