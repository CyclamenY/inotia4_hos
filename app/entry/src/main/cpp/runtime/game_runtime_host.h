#ifndef INOTIA4_RUNTIME_GAME_RUNTIME_HOST_H_
#define INOTIA4_RUNTIME_GAME_RUNTIME_HOST_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

#include "bridge/audio/audio_bridge.h"
#include "bridge/jni_bridge/jni_bridge.h"
#include "bridge/loader/elf_loader.h"
#include "bridge/loader/symbol_router.h"
#include "runtime/frame_pacing.h"
#include "runtime/game_controller.h"

namespace inotia4::runtime {

// NDK/HarmonyOS runtime host binding ElfLoader, SymbolRouter, bionic_compat,
// gles_shim, Hilog JniRuntime, IAudioBackend, and GameController.
// Render-thread methods must only be called from the active EGL render thread.
class GameRuntimeHost {
public:
    GameRuntimeHost() = default;
    ~GameRuntimeHost();

    GameRuntimeHost(const GameRuntimeHost&) = delete;
    GameRuntimeHost& operator=(const GameRuntimeHost&) = delete;

    void ConfigurePaths(std::string filesDir, std::string packageName);
    std::string LibgamePath() const;

    // Loads libgame.so (skipping libHercules.so) and drives the full boot sequence
    // on first call, or notifies SurfaceRecreated + Resume on subsequent calls.
    bool EnsureStartedOnRenderThread(int32_t width, int32_t height);
    bool TickFrameOnRenderThread();
    bool ConsumeRenderRequested();
    void RecordSwapPresentedOnRenderThread();
    void OnSurfaceChangedOnRenderThread(int32_t width, int32_t height);
    void OnSurfaceDestroyedOnRenderThread();
    void OnPauseOnRenderThread();
    void OnResumeOnRenderThread();
    void ShutdownOnRenderThread();

    bool PushTouchEvent(
        TouchAction action,
        int32_t x,
        int32_t y,
        uint8_t pointerId,
        uint8_t pointerCount);

    bool IsRunning() const;
    std::string StatusSummary() const;

    // Thread-safe accessors called from the ArkTS main thread via NAPI.
    void SetSafeInsets(const SafeInsets& insets);
    void SetPlayControlOffsets(const PlayControlOffsets& offsets);
    bool PushBackKeyEvent();
    bridge::jni_bridge::TextInputRequestSnapshot CurrentTextInputRequest() const;
    bool SubmitTextInputResult(uint64_t requestId, bool confirmed, std::string_view utf8Text);
    bridge::jni_bridge::ExitPromptSnapshot CurrentExitPrompt() const;
    bool SubmitExitPromptResult(uint64_t requestId, bool confirmed);

private:
    mutable std::mutex stateMutex_;
    std::string filesDir_;
    std::string packageName_ = "com.cyclameny.inotia4";
    std::string lastError_;
    SafeInsets pendingSafeInsets_{};
    bool pendingSafeInsetsDirty_ = false;
    PlayControlOffsets pendingPlayControlOffsets_{};
    bool pendingPlayControlOffsetsDirty_ = false;
    bool loaded_ = false;
    bool surfaceLostSinceBoot_ = false;

    std::atomic<size_t> cachedBootSteps_{0};
    std::atomic<uintptr_t> cachedBaseAddress_{0};
    std::atomic<int32_t> surfaceWidth_{0};
    std::atomic<int32_t> surfaceHeight_{0};
    std::unique_ptr<bridge::jni_bridge::JniRuntime> jniRuntime_;
    std::unique_ptr<bridge::audio::IAudioBackend> audioBackend_;
    bridge::loader::SymbolRouter router_;
    bridge::loader::ElfLoader loader_;
    GameController controller_;

    mutable std::mutex metricsMutex_;
    SwapMetricsTracker swapMetrics_;

    void ResetSwapMetricsWindow();
};

} // namespace inotia4::runtime

#endif // INOTIA4_RUNTIME_GAME_RUNTIME_HOST_H_
