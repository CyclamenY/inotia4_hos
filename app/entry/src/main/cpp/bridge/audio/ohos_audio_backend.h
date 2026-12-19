#ifndef INOTIA4_BRIDGE_AUDIO_OHOS_AUDIO_BACKEND_H_
#define INOTIA4_BRIDGE_AUDIO_OHOS_AUDIO_BACKEND_H_

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string_view>

#include <ohaudio/native_audiorenderer.h>
#include <ohaudio/native_audiostream_base.h>

#include "bridge/audio/audio_stub.h"
#include "bridge/audio/ogg_audio_backend.h"

namespace inotia4::bridge::audio {

// HarmonyOS OHAudio playback backend wrapping OggAudioBackend's 44100 Hz stereo
// software mixer. Starts the OH_AudioRenderer lazily on first active playback
// and falls back to software-only mixing if renderer creation fails.
class OhosAudioBackend final : public IAudioBackend {
public:
    OhosAudioBackend() = default;
    ~OhosAudioBackend() override;

    OhosAudioBackend(const OhosAudioBackend&) = delete;
    OhosAudioBackend& operator=(const OhosAudioBackend&) = delete;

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
    void Tick() override;

    AudioStateSnapshot Snapshot() const override;

private:
    static OH_AudioData_Callback_Result OnWriteData(
        OH_AudioRenderer* renderer,
        void* userData,
        void* audioData,
        int32_t audioDataSize);
    static void OnInterrupt(
        OH_AudioRenderer* renderer,
        void* userData,
        OH_AudioInterrupt_ForceType type,
        OH_AudioInterrupt_Hint hint);
    static void OnError(
        OH_AudioRenderer* renderer,
        void* userData,
        OH_AudioStream_Result error);

    bool CreateRendererLocked();
    void ReleaseRendererLocked();
    void EnsureRendererRunning();
    void EnsureRendererRunningLocked();
    void SyncRendererAfterChange(bool startIfActive);

    OggAudioBackend mixer_;
    std::mutex rendererMutex_;
    OH_AudioRenderer* renderer_ = nullptr;
    std::atomic<bool> streamActive_{false};
    std::atomic<bool> interruptedByFocus_{false};
    std::atomic<bool> pendingRendererStart_{false};
    std::atomic<bool> needsRecreate_{false};
};

} // namespace inotia4::bridge::audio

#endif // INOTIA4_BRIDGE_AUDIO_OHOS_AUDIO_BACKEND_H_
