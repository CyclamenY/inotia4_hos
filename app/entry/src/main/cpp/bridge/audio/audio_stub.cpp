#include "bridge/audio/audio_stub.h"

#include <algorithm>
#include <limits>
#include <sstream>
#include <utility>

namespace inotia4::bridge::audio {
namespace {

float ClampVolume(float value) {
    if (!(value >= 0.0f)) {
        return 0.0f;
    }
    return std::min(value, 1.0f);
}

} // namespace

SilentAudioBackend::SoundEntry* SilentAudioBackend::FindSoundLocked(int32_t handle) {
    if (!state_.initialized || handle <= 0) {
        return nullptr;
    }
    auto it = sounds_.find(handle);
    return it != sounds_.end() ? &it->second : nullptr;
}

void SilentAudioBackend::RefreshHandleCountsLocked() {
    state_.activeSoundHandles = sounds_.size();
    size_t bgmCount = 0;
    size_t seCount = 0;
    for (const auto& kv : sounds_) {
        if (kv.second.isBgm) {
            ++bgmCount;
        } else {
            ++seCount;
        }
    }
    state_.bgmHandleCount = bgmCount;
    state_.seHandleCount = seCount;
}

void SilentAudioBackend::SetLogCallback(AudioLogCallback callback) {
    std::lock_guard<std::mutex> lock(mutex_);
    logCallback_ = std::move(callback);
}

void SilentAudioBackend::EmitLog(std::string_view message) const {
    AudioLogCallback cb;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cb = logCallback_;
    }
    if (cb) {
        cb(message);
    }
}

bool SilentAudioBackend::Initialize() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        state_.initialized = true;
    }
    EmitLog("SilentAudioBackend initialized (CSoundManager routing stub)");
    return true;
}

void SilentAudioBackend::Shutdown() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        state_.initialized = false;
        state_.bgmPlaying = false;
        state_.paused = false;
        state_.currentBgmTrack.clear();
        activeBgmHandle_ = 0;
        bgmPausedBySystem_ = false;
        sounds_.clear();
        RefreshHandleCountsLocked();
    }
    EmitLog("SilentAudioBackend shutdown");
}

int32_t SilentAudioBackend::CreateSound(std::string_view resolvedPath, bool isBgm) {
    if (resolvedPath.empty()) {
        return -1;
    }
    int32_t handle = -1;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!state_.initialized) {
            return -1;
        }
        handle = AllocateUniquePositiveHandle(nextSoundHandle_, sounds_);
        SoundEntry entry;
        entry.handle = handle;
        entry.resolvedPath = std::string(resolvedPath);
        entry.isBgm = isBgm;
        sounds_.emplace(handle, std::move(entry));
        RefreshHandleCountsLocked();
    }
    std::ostringstream oss;
    oss << "CreateSound(stub) isBgm=" << (isBgm ? "true" : "false")
        << " path=" << resolvedPath << " handle=" << handle;
    EmitLog(oss.str());
    return handle;
}

bool SilentAudioBackend::PrepareSound(int32_t handle) {
    bool isBgm = false;
    std::string path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        SoundEntry* entry = FindSoundLocked(handle);
        if (entry == nullptr) {
            return false;
        }
        entry->prepared = true;
        isBgm = entry->isBgm;
        path = entry->resolvedPath;
    }
    std::ostringstream oss;
    oss << "PrepareSound(stub) handle=" << handle
        << " isBgm=" << (isBgm ? "true" : "false")
        << " path=" << path;
    EmitLog(oss.str());
    return true;
}

bool SilentAudioBackend::PlaySound(int32_t handle, bool loop) {
    bool isBgm = false;
    std::string path;
    float vol = 1.0f;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        SoundEntry* entry = FindSoundLocked(handle);
        if (entry == nullptr) {
            return false;
        }
        entry->loop = loop;
        entry->paused = false;
        entry->playing = !state_.paused;
        isBgm = entry->isBgm;
        path = entry->resolvedPath;
        vol = entry->volume;
        if (entry->isBgm) {
            activeBgmHandle_ = handle;
            bgmPausedBySystem_ = state_.paused;
            state_.currentBgmTrack = entry->resolvedPath;
            state_.bgmLooping = loop;
            state_.bgmPlaying = !state_.paused;
            state_.bgmVolume = entry->volume;
            ++state_.bgmPlayCount;
        } else {
            state_.lastSeTrack = entry->resolvedPath;
            state_.lastSeHandle = handle;
            state_.seVolume = entry->volume;
            ++state_.sePlayCount;
        }
    }
    std::ostringstream oss;
    oss << "PlaySound(stub) isBgm=" << (isBgm ? "true" : "false")
        << " track=" << path
        << " loop=" << (loop ? "true" : "false")
        << " vol=" << vol
        << " handle=" << handle;
    EmitLog(oss.str());
    return true;
}

bool SilentAudioBackend::PauseSound(int32_t handle) {
    bool isBgm = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        SoundEntry* entry = FindSoundLocked(handle);
        if (entry == nullptr || !entry->playing) {
            return false;
        }
        entry->playing = false;
        entry->paused = true;
        isBgm = entry->isBgm;
        if (entry->isBgm && activeBgmHandle_ == handle) {
            state_.bgmPlaying = false;
            bgmPausedBySystem_ = false;
        }
    }
    std::ostringstream oss;
    oss << "PauseSound(stub) handle=" << handle << " isBgm=" << (isBgm ? "true" : "false");
    EmitLog(oss.str());
    return true;
}

bool SilentAudioBackend::ResumeSound(int32_t handle) {
    bool isBgm = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        SoundEntry* entry = FindSoundLocked(handle);
        if (entry == nullptr || !entry->paused) {
            return false;
        }
        entry->paused = false;
        entry->playing = !state_.paused;
        isBgm = entry->isBgm;
        if (entry->isBgm && activeBgmHandle_ == handle) {
            bgmPausedBySystem_ = state_.paused;
            if (!state_.paused) {
                state_.bgmPlaying = true;
            }
        }
    }
    std::ostringstream oss;
    oss << "ResumeSound(stub) handle=" << handle << " isBgm=" << (isBgm ? "true" : "false");
    EmitLog(oss.str());
    return true;
}

bool SilentAudioBackend::StopSound(int32_t handle) {
    bool isBgm = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        SoundEntry* entry = FindSoundLocked(handle);
        if (entry == nullptr) {
            return false;
        }
        entry->playing = false;
        entry->paused = false;
        isBgm = entry->isBgm;
        if (entry->isBgm && activeBgmHandle_ == handle) {
            activeBgmHandle_ = 0;
            bgmPausedBySystem_ = false;
            state_.bgmPlaying = false;
            state_.currentBgmTrack.clear();
        }
    }
    std::ostringstream oss;
    oss << "StopSound(stub) handle=" << handle << " isBgm=" << (isBgm ? "true" : "false");
    EmitLog(oss.str());
    return true;
}

bool SilentAudioBackend::SetSoundVolume(int32_t handle, float volume) {
    const float clamped = ClampVolume(volume);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        SoundEntry* entry = FindSoundLocked(handle);
        if (entry == nullptr) {
            return false;
        }
        entry->volume = clamped;
        if (entry->isBgm && activeBgmHandle_ == handle) {
            state_.bgmVolume = clamped;
        } else if (!entry->isBgm && state_.lastSeHandle == handle) {
            state_.seVolume = clamped;
        }
    }
    std::ostringstream oss;
    oss << "SetSoundVolume(stub) handle=" << handle << " vol=" << clamped;
    EmitLog(oss.str());
    return true;
}

bool SilentAudioBackend::DestroySound(int32_t handle) {
    bool isBgm = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!state_.initialized) {
            return false;
        }
        auto it = sounds_.find(handle);
        if (it == sounds_.end()) {
            return false;
        }
        isBgm = it->second.isBgm;
        if (it->second.isBgm && activeBgmHandle_ == handle) {
            activeBgmHandle_ = 0;
            bgmPausedBySystem_ = false;
            state_.bgmPlaying = false;
            state_.currentBgmTrack.clear();
        }
        sounds_.erase(it);
        RefreshHandleCountsLocked();
    }
    std::ostringstream oss;
    oss << "DestroySound(stub) handle=" << handle << " isBgm=" << (isBgm ? "true" : "false");
    EmitLog(oss.str());
    return true;
}

bool SilentAudioBackend::PlayBgm(std::string_view trackPath, bool loop) {
    if (trackPath.empty()) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!state_.initialized) {
            return false;
        }
        activeBgmHandle_ = 0;
        bgmPausedBySystem_ = state_.paused;
        state_.currentBgmTrack = std::string(trackPath);
        state_.bgmLooping = loop;
        state_.bgmPlaying = !state_.paused;
        ++state_.bgmPlayCount;
    }
    std::ostringstream oss;
    oss << "PlayBgm(stub) track=" << trackPath << " loop=" << (loop ? "true" : "false");
    EmitLog(oss.str());
    return true;
}

void SilentAudioBackend::StopBgm() {
    std::lock_guard<std::mutex> lock(mutex_);
    activeBgmHandle_ = 0;
    bgmPausedBySystem_ = false;
    state_.bgmPlaying = false;
    state_.currentBgmTrack.clear();
    for (auto& kv : sounds_) {
        if (kv.second.isBgm) {
            kv.second.playing = false;
            kv.second.paused = false;
        }
    }
}

void SilentAudioBackend::PauseBgm() {
    std::lock_guard<std::mutex> lock(mutex_);
    bgmPausedBySystem_ = false;
    state_.bgmPlaying = false;
    for (auto& kv : sounds_) {
        if (kv.second.isBgm && kv.second.playing) {
            kv.second.playing = false;
            kv.second.paused = true;
        }
    }
}

void SilentAudioBackend::ResumeBgm() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_.initialized && !state_.paused && !state_.currentBgmTrack.empty()) {
        state_.bgmPlaying = true;
    }
    if (state_.initialized && !state_.paused) {
        for (auto& kv : sounds_) {
            if (kv.second.isBgm && kv.second.paused) {
                kv.second.paused = false;
                kv.second.playing = true;
            }
        }
    }
}

void SilentAudioBackend::SetBgmVolume(float volume) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_.bgmVolume = ClampVolume(volume);
}

int32_t SilentAudioBackend::PlaySe(std::string_view trackPath, float volume) {
    if (trackPath.empty()) {
        return 0;
    }
    int32_t handle = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!state_.initialized) {
            return 0;
        }
        handle = (nextSeHandle_ <= 0 || nextSeHandle_ == std::numeric_limits<int32_t>::max())
                     ? 1
                     : nextSeHandle_;
        nextSeHandle_ = (handle == std::numeric_limits<int32_t>::max()) ? 1 : (handle + 1);
        state_.lastSeTrack = std::string(trackPath);
        state_.lastSeHandle = handle;
        ++state_.sePlayCount;
    }
    std::ostringstream oss;
    oss << "PlaySe(stub) track=" << trackPath
        << " vol=" << ClampVolume(volume)
        << " handle=" << handle;
    EmitLog(oss.str());
    return handle;
}

void SilentAudioBackend::StopSe(int32_t handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = sounds_.find(handle);
    if (it != sounds_.end() && !it->second.isBgm) {
        it->second.playing = false;
        it->second.paused = false;
    }
}

void SilentAudioBackend::StopAllSe() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& kv : sounds_) {
        if (!kv.second.isBgm) {
            kv.second.playing = false;
            kv.second.paused = false;
        }
    }
}

void SilentAudioBackend::SetSeVolume(float volume) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_.seVolume = ClampVolume(volume);
}

void SilentAudioBackend::SetMuted(bool muted) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_.muted = muted;
}

void SilentAudioBackend::PauseAll() {
    std::lock_guard<std::mutex> lock(mutex_);
    state_.paused = true;
    if (state_.bgmPlaying) {
        bgmPausedBySystem_ = true;
    }
    state_.bgmPlaying = false;
    for (auto& kv : sounds_) {
        if (kv.second.isBgm && kv.second.playing) {
            kv.second.playing = false;
        }
    }
}

void SilentAudioBackend::ResumeAll() {
    std::lock_guard<std::mutex> lock(mutex_);
    state_.paused = false;
    if (state_.initialized && bgmPausedBySystem_ && !state_.currentBgmTrack.empty()) {
        state_.bgmPlaying = true;
        if (activeBgmHandle_ > 0) {
            auto it = sounds_.find(activeBgmHandle_);
            if (it != sounds_.end() && !it->second.paused) {
                it->second.playing = true;
            }
        }
    }
    bgmPausedBySystem_ = false;
}

AudioStateSnapshot SilentAudioBackend::Snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

} // namespace inotia4::bridge::audio
