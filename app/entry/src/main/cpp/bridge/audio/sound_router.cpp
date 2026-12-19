#include "bridge/audio/sound_router.h"

#include <algorithm>
#include <sstream>
#include <utility>
#include <vector>

namespace inotia4::bridge::audio {

SoundManagerRouter::SoundManagerRouter(
    IAudioBackend* backend,
    AssetPathResolverFn pathResolver,
    AudioLogCallback logCallback) {
    Configure(backend, std::move(pathResolver), std::move(logCallback));
}

void SoundManagerRouter::Configure(
    IAudioBackend* backend,
    AssetPathResolverFn pathResolver,
    AudioLogCallback logCallback) {
    Detach();
    std::lock_guard<std::mutex> lock(mutex_);
    backend_ = backend;
    pathResolver_ = std::move(pathResolver);
    logCallback_ = std::move(logCallback);
}

void SoundManagerRouter::Detach() {
    IAudioBackend* backend = nullptr;
    std::vector<int32_t> backendHandles;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        backend = backend_;
        backendHandles.reserve(handles_.size());
        for (const auto& kv : handles_) {
            if (kv.second.backendHandle > 0) {
                backendHandles.push_back(kv.second.backendHandle);
            }
        }
        handles_.clear();
        currentBgmHandle_ = -1;
        currentSeHandle_ = -1;
        bgmCategoryVolume_ = 100;
        seCategoryVolume_ = 100;
        backend_ = nullptr;
        pathResolver_ = nullptr;
    }
    if (backend != nullptr) {
        for (int32_t bh : backendHandles) {
            backend->DestroySound(bh);
        }
    }
}

int32_t SoundManagerRouter::ClampVolumeInt(int32_t volume0To100) {
    return std::clamp(volume0To100, 0, 100);
}

float SoundManagerRouter::NormalizeVolume(int32_t volume0To100) {
    return static_cast<float>(ClampVolumeInt(volume0To100)) / 100.0f;
}

SoundManagerRouter::HandleRecord* SoundManagerRouter::FindRecordLocked(int32_t handle) {
    return const_cast<HandleRecord*>(std::as_const(*this).FindRecordLocked(handle));
}

const SoundManagerRouter::HandleRecord* SoundManagerRouter::FindRecordLocked(int32_t handle) const {
    if (backend_ == nullptr || handle <= 0) {
        return nullptr;
    }
    auto it = handles_.find(handle);
    return it != handles_.end() ? &it->second : nullptr;
}

void SoundManagerRouter::ClearCurrentIfMatchLocked(int32_t handle) {
    if (currentBgmHandle_ == handle) {
        currentBgmHandle_ = -1;
    }
    if (currentSeHandle_ == handle) {
        currentSeHandle_ = -1;
    }
}

void SoundManagerRouter::EmitLog(std::string_view message) const {
    AudioLogCallback cb;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cb = logCallback_;
    }
    if (cb) {
        cb(message);
    }
}

int32_t SoundManagerRouter::SoundCreate(std::string_view virtualPath, bool isBgm) {
    if (virtualPath.empty()) {
        EmitLog("[SoundRouter] soundCreate rejected empty path");
        return -1;
    }

    int32_t publicHandle = -1;
    std::string resolvedPath;
    bool missingAsset = false;
    bool notConfigured = false;
    bool backendFailed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (backend_ == nullptr || !pathResolver_) {
            notConfigured = true;
        } else {
            resolvedPath = pathResolver_(virtualPath);
            if (resolvedPath.empty()) {
                missingAsset = true;
            } else {
                const int32_t initialVol = isBgm ? bgmCategoryVolume_ : seCategoryVolume_;
                const int32_t backendHandle = backend_->CreateSound(resolvedPath, isBgm);
                if (backendHandle <= 0) {
                    backendFailed = true;
                } else {
                    (void)backend_->SetSoundVolume(backendHandle, NormalizeVolume(initialVol));
                    publicHandle = AllocateUniquePositiveHandle(nextHandle_, handles_);

                    HandleRecord rec;
                    rec.info.handle = publicHandle;
                    rec.info.virtualPath = std::string(virtualPath);
                    rec.info.resolvedPath = resolvedPath;
                    rec.info.isBgm = isBgm;
                    rec.info.volume = initialVol;
                    rec.info.state = SoundLifecycleState::kCreated;
                    rec.backendHandle = backendHandle;
                    handles_.emplace(publicHandle, std::move(rec));
                }
            }
        }
    }

    if (notConfigured) {
        EmitLog("[SoundRouter] soundCreate failed: router not configured");
        return -1;
    }
    if (missingAsset) {
        std::ostringstream oss;
        oss << "[SoundRouter] soundCreate asset not found: path=" << virtualPath
            << " isBgm=" << (isBgm ? "true" : "false");
        EmitLog(oss.str());
        return -1;
    }
    if (backendFailed) {
        std::ostringstream oss;
        oss << "[SoundRouter] backend CreateSound failed: resolved=" << resolvedPath;
        EmitLog(oss.str());
        return -1;
    }

    std::ostringstream oss;
    oss << "[SoundRouter] soundCreate ok: handle=" << publicHandle
        << " isBgm=" << (isBgm ? "true" : "false")
        << " virtual=" << virtualPath
        << " resolved=" << resolvedPath;
    EmitLog(oss.str());
    return publicHandle;
}

bool SoundManagerRouter::SoundPrepare(int32_t handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    HandleRecord* rec = FindRecordLocked(handle);
    if (rec == nullptr || !backend_->PrepareSound(rec->backendHandle)) {
        return false;
    }
    if (rec->info.state == SoundLifecycleState::kCreated) {
        rec->info.state = SoundLifecycleState::kPrepared;
    }
    return true;
}

bool SoundManagerRouter::SoundPlay(int32_t handle, bool loop) {
    std::lock_guard<std::mutex> lock(mutex_);
    HandleRecord* rec = FindRecordLocked(handle);
    if (rec == nullptr || !backend_->PlaySound(rec->backendHandle, loop)) {
        return false;
    }
    rec->info.loop = loop;
    rec->info.state = SoundLifecycleState::kPlaying;
    if (rec->info.isBgm) {
        currentBgmHandle_ = handle;
    } else {
        currentSeHandle_ = handle;
    }
    return true;
}

bool SoundManagerRouter::SoundPause(int32_t handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    HandleRecord* rec = FindRecordLocked(handle);
    if (rec == nullptr || !backend_->PauseSound(rec->backendHandle)) {
        return false;
    }
    rec->info.state = SoundLifecycleState::kPaused;
    return true;
}

bool SoundManagerRouter::SoundResume(int32_t handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    HandleRecord* rec = FindRecordLocked(handle);
    if (rec == nullptr || !backend_->ResumeSound(rec->backendHandle)) {
        return false;
    }
    rec->info.state = SoundLifecycleState::kPlaying;
    return true;
}

bool SoundManagerRouter::SoundStop(int32_t handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    HandleRecord* rec = FindRecordLocked(handle);
    if (rec == nullptr || !backend_->StopSound(rec->backendHandle)) {
        return false;
    }
    rec->info.state = SoundLifecycleState::kStopped;
    ClearCurrentIfMatchLocked(handle);
    return true;
}

bool SoundManagerRouter::SoundSetVolume(int32_t handle, int32_t volume0To100) {
    const int32_t clamped = ClampVolumeInt(volume0To100);
    const float normalized = NormalizeVolume(clamped);
    std::lock_guard<std::mutex> lock(mutex_);
    HandleRecord* rec = FindRecordLocked(handle);
    if (rec == nullptr || !backend_->SetSoundVolume(rec->backendHandle, normalized)) {
        return false;
    }
    rec->info.volume = clamped;
    return true;
}

int32_t SoundManagerRouter::SoundGetVolume(int32_t handle) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const HandleRecord* rec = FindRecordLocked(handle);
    return rec != nullptr ? rec->info.volume : -1;
}

bool SoundManagerRouter::SoundDestroy(int32_t handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    HandleRecord* rec = FindRecordLocked(handle);
    if (rec == nullptr) {
        return false;
    }
    const int32_t backendHandle = rec->backendHandle;
    ClearCurrentIfMatchLocked(handle);
    handles_.erase(handle);
    return backend_->DestroySound(backendHandle);
}

int32_t SoundManagerRouter::GetCurrentPlaying(bool isBgm) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return isBgm ? currentBgmHandle_ : currentSeHandle_;
}

int32_t SoundManagerRouter::GetCategoryVolume(bool isBgm) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return isBgm ? bgmCategoryVolume_ : seCategoryVolume_;
}

bool SoundManagerRouter::SetCategoryVolume(int32_t volume0To100, bool isBgm) {
    const int32_t clamped = ClampVolumeInt(volume0To100);
    const float normalized = NormalizeVolume(clamped);
    std::lock_guard<std::mutex> lock(mutex_);
    if (isBgm) {
        bgmCategoryVolume_ = clamped;
    } else {
        seCategoryVolume_ = clamped;
    }
    if (backend_ == nullptr) {
        return false;
    }
    if (isBgm) {
        backend_->SetBgmVolume(normalized);
    } else {
        backend_->SetSeVolume(normalized);
    }
    for (auto& kv : handles_) {
        if (kv.second.info.isBgm == isBgm) {
            kv.second.info.volume = clamped;
            backend_->SetSoundVolume(kv.second.backendHandle, normalized);
        }
    }
    return true;
}

void SoundManagerRouter::StopCurrent(bool isBgm) {
    std::lock_guard<std::mutex> lock(mutex_);
    const int32_t target = isBgm ? currentBgmHandle_ : currentSeHandle_;
    HandleRecord* rec = FindRecordLocked(target);
    if (rec == nullptr) {
        return;
    }
    backend_->StopSound(rec->backendHandle);
    rec->info.state = SoundLifecycleState::kStopped;
    ClearCurrentIfMatchLocked(target);
}

void SoundManagerRouter::StopAll(bool isBgm) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (backend_ == nullptr) {
        return;
    }
    for (auto& kv : handles_) {
        if (kv.second.info.isBgm == isBgm) {
            backend_->StopSound(kv.second.backendHandle);
            kv.second.info.state = SoundLifecycleState::kStopped;
        }
    }
    if (isBgm) {
        currentBgmHandle_ = -1;
    } else {
        currentSeHandle_ = -1;
    }
}

std::optional<SoundHandleInfo> SoundManagerRouter::InspectHandle(int32_t handle) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const HandleRecord* rec = FindRecordLocked(handle);
    if (rec == nullptr) {
        return std::nullopt;
    }
    return rec->info;
}

size_t SoundManagerRouter::ActiveHandleCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return handles_.size();
}

} // namespace inotia4::bridge::audio
