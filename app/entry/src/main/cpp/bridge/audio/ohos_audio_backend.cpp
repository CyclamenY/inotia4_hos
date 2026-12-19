#include "bridge/audio/ohos_audio_backend.h"

#include <hilog/log.h>
#include <ohaudio/native_audio_stream_manager.h>
#include <ohaudio/native_audiorenderer.h>
#include <ohaudio/native_audiostream_base.h>
#include <ohaudio/native_audiostreambuilder.h>

#include <cstddef>
#include <cstring>
#include <utility>

#undef LOG_DOMAIN
#undef LOG_TAG
#define LOG_DOMAIN 0x0000
#define LOG_TAG "Inotia4Audio"

namespace inotia4::bridge::audio {
namespace {

struct StreamBuilderDeleter {
    void operator()(OH_AudioStreamBuilder* builder) const {
        if (builder != nullptr) {
            OH_AudioStreamBuilder_Destroy(builder);
        }
    }
};

constexpr float kDuckGain = 0.3f;
constexpr float kNormalGain = 1.0f;

} // namespace

OhosAudioBackend::~OhosAudioBackend() {
    Shutdown();
}

void OhosAudioBackend::SetLogCallback(AudioLogCallback callback) {
    mixer_.SetLogCallback(std::move(callback));
}

bool OhosAudioBackend::Initialize() {
    streamActive_.store(false, std::memory_order_release);
    interruptedByFocus_.store(false, std::memory_order_release);
    pendingRendererStart_.store(false, std::memory_order_release);
    needsRecreate_.store(false, std::memory_order_release);

    if (!mixer_.Initialize()) {
        return false;
    }

    std::lock_guard<std::mutex> lock(rendererMutex_);
    ReleaseRendererLocked();
    if (!CreateRendererLocked()) {
        OH_LOG_WARN(
            LOG_APP,
            "OHAudio renderer unavailable; continuing with software-only OggAudioBackend fallback");
    }
    return true;
}

void OhosAudioBackend::Shutdown() {
    streamActive_.store(false, std::memory_order_release);
    interruptedByFocus_.store(false, std::memory_order_release);
    pendingRendererStart_.store(false, std::memory_order_release);
    needsRecreate_.store(false, std::memory_order_release);

    {
        std::lock_guard<std::mutex> lock(rendererMutex_);
        ReleaseRendererLocked();
    }
    mixer_.Shutdown();
}

// HarmonyOS OHAudio architecture notes (for C++ readers new to HarmonyOS NDK):
// - OHAudio is HarmonyOS's C/C++ low-latency PCM audio API (`libohaudio.so`). We configure a
//   single playback stream using `OH_AudioStreamBuilder` (sampling rate, channel layout,
//   S16LE sample format, `AUDIOSTREAM_USAGE_GAME`, and FAST vs NORMAL latency mode queried via
//   `OH_AudioStreamManager_IsFastPlaybackSupported`) and materialize an `OH_AudioRenderer*`.
// - OHAudio pulls mixed PCM frames on a high-priority OS audio thread via `OnWriteData`.
//   Because `OH_AudioRenderer_Pause/Stop/Release` synchronously wait for any active callback to
//   finish, `OnWriteData` MUST NOT lock `rendererMutex_` or call stream-control APIs; it only
//   checks `streamActive_` and mixes pre-decoded/in-memory audio inside `mixer_`.
// - Audio focus interruptions arrive via `OnInterrupt` (`AUDIOSTREAM_INTERRUPT_FORCE` means the
//   OS already paused/stopped/ducked the stream; `HINT_RESUME` arrives as `INTERRUPT_SHARE`,
//   meaning the app should call `OH_AudioRenderer_Start`). Both `OnInterrupt` and `OnError`
//   defer renderer start/recreation to `Tick()` on the game/render thread to avoid lock cycles.

int32_t OhosAudioBackend::CreateSound(std::string_view resolvedPath, bool isBgm) {
    Tick();
    return mixer_.CreateSound(resolvedPath, isBgm);
}

bool OhosAudioBackend::PrepareSound(int32_t handle) {
    Tick();
    return mixer_.PrepareSound(handle);
}

bool OhosAudioBackend::PlaySound(int32_t handle, bool loop) {
    const bool ok = mixer_.PlaySound(handle, loop);
    SyncRendererAfterChange(ok);
    return ok;
}

bool OhosAudioBackend::PauseSound(int32_t handle) {
    Tick();
    return mixer_.PauseSound(handle);
}

bool OhosAudioBackend::ResumeSound(int32_t handle) {
    const bool ok = mixer_.ResumeSound(handle);
    SyncRendererAfterChange(ok);
    return ok;
}

bool OhosAudioBackend::StopSound(int32_t handle) {
    Tick();
    return mixer_.StopSound(handle);
}

bool OhosAudioBackend::SetSoundVolume(int32_t handle, float volume) {
    Tick();
    return mixer_.SetSoundVolume(handle, volume);
}

bool OhosAudioBackend::DestroySound(int32_t handle) {
    Tick();
    return mixer_.DestroySound(handle);
}

bool OhosAudioBackend::PlayBgm(std::string_view trackPath, bool loop) {
    const bool ok = mixer_.PlayBgm(trackPath, loop);
    SyncRendererAfterChange(ok);
    return ok;
}

void OhosAudioBackend::StopBgm() {
    Tick();
    mixer_.StopBgm();
}

void OhosAudioBackend::PauseBgm() {
    Tick();
    mixer_.PauseBgm();
}

void OhosAudioBackend::ResumeBgm() {
    mixer_.ResumeBgm();
    SyncRendererAfterChange(true);
}

void OhosAudioBackend::SetBgmVolume(float volume) {
    Tick();
    mixer_.SetBgmVolume(volume);
}

int32_t OhosAudioBackend::PlaySe(std::string_view trackPath, float volume) {
    const int32_t handle = mixer_.PlaySe(trackPath, volume);
    SyncRendererAfterChange(handle > 0);
    return handle;
}

void OhosAudioBackend::StopSe(int32_t handle) {
    Tick();
    mixer_.StopSe(handle);
}

void OhosAudioBackend::StopAllSe() {
    Tick();
    mixer_.StopAllSe();
}

void OhosAudioBackend::SetSeVolume(float volume) {
    Tick();
    mixer_.SetSeVolume(volume);
}

void OhosAudioBackend::SetMuted(bool muted) {
    Tick();
    mixer_.SetMuted(muted);
}

void OhosAudioBackend::PauseAll() {
    interruptedByFocus_.store(false, std::memory_order_release);
    pendingRendererStart_.store(false, std::memory_order_release);
    streamActive_.store(false, std::memory_order_release);
    mixer_.PauseAll();

    std::lock_guard<std::mutex> lock(rendererMutex_);
    if (renderer_ == nullptr) {
        return;
    }
    OH_AudioStream_State state = AUDIOSTREAM_STATE_INVALID;
    if (OH_AudioRenderer_GetCurrentState(renderer_, &state) == AUDIOSTREAM_SUCCESS &&
        state == AUDIOSTREAM_STATE_RUNNING) {
        const OH_AudioStream_Result res = OH_AudioRenderer_Pause(renderer_);
        if (res != AUDIOSTREAM_SUCCESS) {
            OH_LOG_WARN(LOG_APP, "OH_AudioRenderer_Pause failed: %{public}d", static_cast<int>(res));
        }
    }
}

void OhosAudioBackend::ResumeAll() {
    interruptedByFocus_.store(false, std::memory_order_release);
    pendingRendererStart_.store(false, std::memory_order_release);
    mixer_.ResumeAll();
    if (mixer_.HasActivePlayback()) {
        EnsureRendererRunning();
    }
}

void OhosAudioBackend::Tick() {
    if (interruptedByFocus_.load(std::memory_order_acquire) || !mixer_.HasActivePlayback()) {
        return;
    }
    const bool pendingStart = pendingRendererStart_.exchange(false, std::memory_order_acq_rel);
    const bool needsRecreate = needsRecreate_.load(std::memory_order_acquire);
    if (pendingStart || needsRecreate) {
        EnsureRendererRunning();
    }
}

AudioStateSnapshot OhosAudioBackend::Snapshot() const {
    return mixer_.Snapshot();
}

bool OhosAudioBackend::CreateRendererLocked() {
    OH_AudioStreamBuilder* rawBuilder = nullptr;
    OH_AudioStream_Result res =
        OH_AudioStreamBuilder_Create(&rawBuilder, AUDIOSTREAM_TYPE_RENDERER);
    std::unique_ptr<OH_AudioStreamBuilder, StreamBuilderDeleter> builder(rawBuilder);
    if (res != AUDIOSTREAM_SUCCESS || !builder) {
        OH_LOG_WARN(
            LOG_APP,
            "OH_AudioStreamBuilder_Create failed: %{public}d",
            static_cast<int>(res));
        return false;
    }

    auto setParam = [](OH_AudioStream_Result r, const char* step) -> bool {
        if (r != AUDIOSTREAM_SUCCESS) {
            OH_LOG_WARN(
                LOG_APP,
                "OHAudio builder %{public}s failed: %{public}d",
                step,
                static_cast<int>(r));
            return false;
        }
        return true;
    };

    if (!setParam(OH_AudioStreamBuilder_SetSamplingRate(builder.get(), kMixerSampleRate), "SetSamplingRate") ||
        !setParam(OH_AudioStreamBuilder_SetChannelCount(builder.get(), kMixerChannels), "SetChannelCount") ||
        !setParam(OH_AudioStreamBuilder_SetChannelLayout(builder.get(), CH_LAYOUT_STEREO), "SetChannelLayout") ||
        !setParam(OH_AudioStreamBuilder_SetSampleFormat(builder.get(), AUDIOSTREAM_SAMPLE_S16LE), "SetSampleFormat") ||
        !setParam(OH_AudioStreamBuilder_SetEncodingType(builder.get(), AUDIOSTREAM_ENCODING_TYPE_RAW), "SetEncodingType") ||
        !setParam(OH_AudioStreamBuilder_SetRendererInfo(builder.get(), AUDIOSTREAM_USAGE_GAME), "SetRendererInfo")) {
        return false;
    }

    OH_AudioStreamInfo streamInfo{};
    streamInfo.samplingRate = kMixerSampleRate;
    streamInfo.channelLayout = CH_LAYOUT_STEREO;
    streamInfo.encodingType = AUDIOSTREAM_ENCODING_TYPE_RAW;
    streamInfo.sampleFormat = AUDIOSTREAM_SAMPLE_S16LE;

    OH_AudioStream_LatencyMode latencyMode = AUDIOSTREAM_LATENCY_MODE_NORMAL;
    OH_AudioStreamManager* streamManager = nullptr;
    if (OH_AudioManager_GetAudioStreamManager(&streamManager) == AUDIOCOMMON_RESULT_SUCCESS &&
        streamManager != nullptr &&
        OH_AudioStreamManager_IsFastPlaybackSupported(
            streamManager, &streamInfo, AUDIOSTREAM_USAGE_GAME)) {
        latencyMode = AUDIOSTREAM_LATENCY_MODE_FAST;
    }
    if (!setParam(OH_AudioStreamBuilder_SetLatencyMode(builder.get(), latencyMode), "SetLatencyMode")) {
        return false;
    }

    if (!setParam(
            OH_AudioStreamBuilder_SetRendererWriteDataCallback(
                builder.get(), &OhosAudioBackend::OnWriteData, this),
            "SetRendererWriteDataCallback") ||
        !setParam(
            OH_AudioStreamBuilder_SetRendererInterruptCallback(
                builder.get(), &OhosAudioBackend::OnInterrupt, this),
            "SetRendererInterruptCallback") ||
        !setParam(
            OH_AudioStreamBuilder_SetRendererErrorCallback(
                builder.get(), &OhosAudioBackend::OnError, this),
            "SetRendererErrorCallback")) {
        return false;
    }

    OH_AudioRenderer* newRenderer = nullptr;
    res = OH_AudioStreamBuilder_GenerateRenderer(builder.get(), &newRenderer);
    builder.reset();
    if (res != AUDIOSTREAM_SUCCESS || newRenderer == nullptr) {
        OH_LOG_WARN(
            LOG_APP,
            "OH_AudioStreamBuilder_GenerateRenderer failed: %{public}d",
            static_cast<int>(res));
        return false;
    }

    OH_AudioStream_FastStatus fastStatus = AUDIOSTREAM_FASTSTATUS_NORMAL;
    const OH_AudioStream_Result fastRes = OH_AudioRenderer_GetFastStatus(newRenderer, &fastStatus);
    OH_LOG_INFO(
        LOG_APP,
        "OHAudio renderer created (requested=%{public}s, fastStatus=%{public}d, fastRes=%{public}d)",
        latencyMode == AUDIOSTREAM_LATENCY_MODE_FAST ? "FAST" : "NORMAL",
        static_cast<int>(fastStatus),
        static_cast<int>(fastRes));

    renderer_ = newRenderer;
    return true;
}

void OhosAudioBackend::ReleaseRendererLocked() {
    if (renderer_ == nullptr) {
        return;
    }
    OH_AudioStream_State state = AUDIOSTREAM_STATE_INVALID;
    if (OH_AudioRenderer_GetCurrentState(renderer_, &state) == AUDIOSTREAM_SUCCESS &&
        (state == AUDIOSTREAM_STATE_RUNNING || state == AUDIOSTREAM_STATE_PAUSED)) {
        const OH_AudioStream_Result stopRes = OH_AudioRenderer_Stop(renderer_);
        if (stopRes != AUDIOSTREAM_SUCCESS) {
            OH_LOG_WARN(
                LOG_APP,
                "OH_AudioRenderer_Stop failed: %{public}d",
                static_cast<int>(stopRes));
        }
    }
    const OH_AudioStream_Result releaseRes = OH_AudioRenderer_Release(renderer_);
    if (releaseRes != AUDIOSTREAM_SUCCESS) {
        OH_LOG_WARN(
            LOG_APP,
            "OH_AudioRenderer_Release failed: %{public}d",
            static_cast<int>(releaseRes));
    }
    renderer_ = nullptr;
}

void OhosAudioBackend::EnsureRendererRunning() {
    pendingRendererStart_.store(false, std::memory_order_release);
    std::lock_guard<std::mutex> lock(rendererMutex_);
    EnsureRendererRunningLocked();
}

void OhosAudioBackend::EnsureRendererRunningLocked() {
    if (needsRecreate_.exchange(false, std::memory_order_acq_rel)) {
        ReleaseRendererLocked();
        CreateRendererLocked();
    }
    if (renderer_ == nullptr || interruptedByFocus_.load(std::memory_order_acquire)) {
        return;
    }

    OH_AudioStream_State state = AUDIOSTREAM_STATE_INVALID;
    if (OH_AudioRenderer_GetCurrentState(renderer_, &state) != AUDIOSTREAM_SUCCESS) {
        return;
    }
    if (state == AUDIOSTREAM_STATE_RUNNING) {
        streamActive_.store(true, std::memory_order_release);
        return;
    }
    if (state == AUDIOSTREAM_STATE_PREPARED ||
        state == AUDIOSTREAM_STATE_PAUSED ||
        state == AUDIOSTREAM_STATE_STOPPED ||
        state == AUDIOSTREAM_STATE_NEW) {
        streamActive_.store(true, std::memory_order_release);
        const OH_AudioStream_Result startRes = OH_AudioRenderer_Start(renderer_);
        if (startRes != AUDIOSTREAM_SUCCESS) {
            streamActive_.store(false, std::memory_order_release);
            OH_LOG_WARN(
                LOG_APP,
                "OH_AudioRenderer_Start failed: %{public}d",
                static_cast<int>(startRes));
        }
    }
}

void OhosAudioBackend::SyncRendererAfterChange(bool startIfActive) {
    if (startIfActive && mixer_.HasActivePlayback()) {
        EnsureRendererRunning();
    } else {
        Tick();
    }
}

OH_AudioData_Callback_Result OhosAudioBackend::OnWriteData(
    OH_AudioRenderer* /*renderer*/,
    void* userData,
    void* audioData,
    int32_t audioDataSize) {
    if (audioData == nullptr || audioDataSize <= 0) {
        return AUDIO_DATA_CALLBACK_RESULT_INVALID;
    }
    auto* self = static_cast<OhosAudioBackend*>(userData);
    const size_t totalBytes = static_cast<size_t>(audioDataSize);
    if (self == nullptr || !self->streamActive_.load(std::memory_order_acquire)) {
        std::memset(audioData, 0, totalBytes);
        return AUDIO_DATA_CALLBACK_RESULT_VALID;
    }

    constexpr size_t kBytesPerFrame = sizeof(int16_t) * static_cast<size_t>(kMixerChannels);
    const size_t frameCount = totalBytes / kBytesPerFrame;
    const size_t renderedBytes = frameCount * kBytesPerFrame;
    if (frameCount > 0) {
        self->mixer_.RenderFrames(static_cast<int16_t*>(audioData), frameCount);
    }
    if (renderedBytes < totalBytes) {
        std::memset(
            static_cast<uint8_t*>(audioData) + renderedBytes,
            0,
            totalBytes - renderedBytes);
    }
    return AUDIO_DATA_CALLBACK_RESULT_VALID;
}

void OhosAudioBackend::OnInterrupt(
    OH_AudioRenderer* /*renderer*/,
    void* userData,
    OH_AudioInterrupt_ForceType type,
    OH_AudioInterrupt_Hint hint) {
    auto* self = static_cast<OhosAudioBackend*>(userData);
    if (self == nullptr) {
        return;
    }
    OH_LOG_INFO(
        LOG_APP,
        "OHAudio interrupt event: forceType=%{public}d hint=%{public}d",
        static_cast<int>(type),
        static_cast<int>(hint));

    if (type == AUDIOSTREAM_INTERRUPT_FORCE &&
        (hint == AUDIOSTREAM_INTERRUPT_HINT_PAUSE ||
         hint == AUDIOSTREAM_INTERRUPT_HINT_STOP)) {
        self->interruptedByFocus_.store(true, std::memory_order_release);
        self->streamActive_.store(false, std::memory_order_release);
        self->pendingRendererStart_.store(false, std::memory_order_release);
        self->mixer_.PauseAll();
        return;
    }

    switch (hint) {
        case AUDIOSTREAM_INTERRUPT_HINT_DUCK:
            self->mixer_.SetDuckGain(kDuckGain);
            break;
        case AUDIOSTREAM_INTERRUPT_HINT_UNDUCK:
            self->mixer_.SetDuckGain(kNormalGain);
            break;
        case AUDIOSTREAM_INTERRUPT_HINT_RESUME:
            if (self->interruptedByFocus_.exchange(false, std::memory_order_acq_rel)) {
                self->mixer_.ResumeAll();
                self->pendingRendererStart_.store(true, std::memory_order_release);
            }
            break;
        default:
            break;
    }
}

void OhosAudioBackend::OnError(
    OH_AudioRenderer* /*renderer*/,
    void* userData,
    OH_AudioStream_Result error) {
    OH_LOG_ERROR(LOG_APP, "OHAudio renderer error callback: %{public}d", static_cast<int>(error));
    auto* self = static_cast<OhosAudioBackend*>(userData);
    if (self == nullptr) {
        return;
    }
    self->streamActive_.store(false, std::memory_order_release);
    self->needsRecreate_.store(true, std::memory_order_release);
}

} // namespace inotia4::bridge::audio
