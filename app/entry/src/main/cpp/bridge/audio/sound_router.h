#ifndef INOTIA4_BRIDGE_AUDIO_SOUND_ROUTER_H_
#define INOTIA4_BRIDGE_AUDIO_SOUND_ROUTER_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "bridge/audio/audio_stub.h"

namespace inotia4::bridge::audio {

using AssetPathResolverFn = std::function<std::string(std::string_view virtualPath)>;

enum class SoundLifecycleState {
    kCreated = 0,
    kPrepared,
    kPlaying,
    kPaused,
    kStopped,
};

struct SoundHandleInfo {
    int32_t handle = -1;
    std::string virtualPath;
    std::string resolvedPath;
    bool isBgm = false;
    bool loop = false;
    int32_t volume = 100; // 0..100 integer scale per CSoundManager contract
    SoundLifecycleState state = SoundLifecycleState::kCreated;
};

// Pure C++ scheduler/router translating CSoundManager's handle-based JNI contract
// (0..100 volume scale, virtual asset paths without `.jpg`, BGM/SE streaming flag)
// onto IAudioBackend + sandbox path resolution. Zero HarmonyOS NDK dependencies.
class SoundManagerRouter {
public:
    SoundManagerRouter() = default;
    SoundManagerRouter(
        IAudioBackend* backend,
        AssetPathResolverFn pathResolver,
        AudioLogCallback logCallback = {});

    void Configure(
        IAudioBackend* backend,
        AssetPathResolverFn pathResolver,
        AudioLogCallback logCallback = {});
    void Detach();

    int32_t SoundCreate(std::string_view virtualPath, bool isBgm);
    bool SoundPrepare(int32_t handle);
    bool SoundPlay(int32_t handle, bool loop);
    bool SoundPause(int32_t handle);
    bool SoundResume(int32_t handle);
    bool SoundStop(int32_t handle);
    bool SoundSetVolume(int32_t handle, int32_t volume0To100);
    int32_t SoundGetVolume(int32_t handle) const;
    bool SoundDestroy(int32_t handle);

    int32_t GetCurrentPlaying(bool isBgm) const;
    int32_t GetCategoryVolume(bool isBgm) const;
    bool SetCategoryVolume(int32_t volume0To100, bool isBgm);
    void StopCurrent(bool isBgm);
    void StopAll(bool isBgm);

    std::optional<SoundHandleInfo> InspectHandle(int32_t handle) const;
    size_t ActiveHandleCount() const;

    static int32_t ClampVolumeInt(int32_t volume0To100);
    static float NormalizeVolume(int32_t volume0To100);

private:
    struct HandleRecord {
        SoundHandleInfo info;
        int32_t backendHandle = -1;
    };

    HandleRecord* FindRecordLocked(int32_t handle);
    const HandleRecord* FindRecordLocked(int32_t handle) const;
    void ClearCurrentIfMatchLocked(int32_t handle);
    void EmitLog(std::string_view message) const;

    mutable std::mutex mutex_;
    IAudioBackend* backend_ = nullptr;
    AssetPathResolverFn pathResolver_;
    AudioLogCallback logCallback_;
    std::unordered_map<int32_t, HandleRecord> handles_;
    int32_t nextHandle_ = 1;
    int32_t currentBgmHandle_ = -1;
    int32_t currentSeHandle_ = -1;
    int32_t bgmCategoryVolume_ = 100;
    int32_t seCategoryVolume_ = 100;
};

} // namespace inotia4::bridge::audio

#endif // INOTIA4_BRIDGE_AUDIO_SOUND_ROUTER_H_
