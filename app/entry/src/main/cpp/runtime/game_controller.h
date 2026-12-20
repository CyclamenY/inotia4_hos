#ifndef INOTIA4_RUNTIME_GAME_CONTROLLER_H_
#define INOTIA4_RUNTIME_GAME_CONTROLLER_H_

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "bridge/audio/audio_stub.h"
#include "bridge/audio/sound_router.h"
#include "bridge/jni_bridge/cfont_hooks.h"
#include "bridge/jni_bridge/cresource_hooks.h"
#include "bridge/jni_bridge/jni_entry_wrappers.h"
#include "bridge/jni_bridge/jni_runtime.h"
#include "bridge/jni_bridge/platform_hooks.h"
#include "bridge/jni_bridge/text_input_hooks.h"
#include "runtime/event_ring_buffer.h"
#include "runtime/play_control_layout.h"

namespace inotia4::runtime {

enum class GameLifecycleState {
    kUnloaded = 0,
    kRunning,
    kPaused,
    kDestroyed,
    kFailed,
};

const char* GameLifecycleStateName(GameLifecycleState state);

struct SafeInsets {
    int32_t left = 0;
    int32_t top = 0;
    int32_t right = 0;
    int32_t bottom = 0;
};

struct GameControllerConfig {
    std::string filesDir;
    std::string packageName = "com.cyclameny.inotia4";
    int32_t width = 1280;
    int32_t height = 720;
    SafeInsets safeInsets{};
    int32_t tzRawOffsetMs = 28800000;
    int32_t fontBufferWidth = 512;
    int32_t fontBufferHeight = 512;
    std::shared_ptr<bridge::jni_bridge::IFontRasterizer> fontRasterizer;
};

// Exact 12 wrapper class names registered by CWrapper.nativeSetClass (docs/loader_and_abi.md §4).
inline constexpr std::array<const char*, 12> kWrapperClassNames = {
    "com.com2us.wrapper.game.CGameManager",
    "com.com2us.wrapper.media.CSoundManager",
    "com.com2us.wrapper.ui.CTextInput",
    "com.com2us.wrapper.ui.CUserInput",
    "com.com2us.wrapper.font.CFont",
    "com.com2us.wrapper.font.CSGLFont",
    "com.com2us.wrapper.kernel.CEventHandler",
    "com.com2us.wrapper.WrapperUserDefined",
    "com.com2us.wrapper.utility.CUtility",
    "com.com2us.wrapper.network.CHttpManager",
    "com.com2us.wrapper.function.CFunctionTaskRunner",
    "com.com2us.wrapper.sensor.CSensor",
};

// Pure C++ orchestrator for libgame.so's verified JNI startup, per-frame tick,
// lifecycle transitions, and touch event injection.
class GameController {
public:
    using InitArrayFn = std::function<bool(std::string* error)>;
    using TraceCallback = std::function<void(std::string_view step)>;

    GameController();
    ~GameController();

    GameController(const GameController&) = delete;
    GameController& operator=(const GameController&) = delete;

    // Executes the verified boot sequence on the caller's thread (EGL render thread).
    bool Boot(
        const GameControllerConfig& config,
        bridge::jni_bridge::JniRuntime& runtime,
        bridge::audio::IAudioBackend& audioBackend,
        const bridge::jni_bridge::SymbolLookupFn& symbolLookup,
        const InitArrayFn& runInitArrayFn,
        TraceCallback traceCallback = {},
        std::string* outError = nullptr);

    // Advances one frame (CWrapperKernel.nativeProcess) while kRunning.
    bool TickFrame();

    // Render-on-demand flag driven by CGameManager.requestRender()V.
    void NotifyRenderRequested();
    bool ConsumeRenderRequested();

    void SetSafeInsets(const SafeInsets& insets);
    void SetPlayControlOffsets(const PlayControlOffsets& offsets);
    void OnSurfaceChanged(int32_t width, int32_t height);
    void OnSurfaceRecreated(int32_t width, int32_t height);
    void OnPause();
    void OnResume();
    void OnDestroy();

    bool PushTouchEvent(
        TouchAction action,
        int32_t x,
        int32_t y,
        uint8_t pointerId,
        uint8_t pointerCount);
    bool PushKeyEvent(KeyAction action, int32_t androidKeyCode);
    bool PushBackKeyEvent();

    GameLifecycleState State() const { return state_.load(std::memory_order_acquire); }
    uint64_t FrameCount() const { return frameCount_.load(std::memory_order_relaxed); }
    const std::vector<std::string>& BootTrace() const { return bootTrace_; }
    const std::shared_ptr<bridge::jni_bridge::SandboxResourceRegistry>& ResourceRegistry() const {
        return resourceRegistry_;
    }
    const std::shared_ptr<bridge::jni_bridge::TextInputBridge>& TextInput() const {
        return textInputBridge_;
    }
    const std::shared_ptr<bridge::jni_bridge::ExitPromptBridge>& ExitPrompt() const {
        return exitPromptBridge_;
    }
    const std::shared_ptr<bridge::audio::SoundManagerRouter>& SoundRouter() const {
        return soundRouter_;
    }
    const bridge::jni_bridge::GameJniEntrypoints& Entrypoints() const { return entrypoints_; }
    const GameControllerConfig& Config() const { return config_; }

private:
    void RecordStep(std::string_view step, const TraceCallback& cb);
    void ReleaseGlobalRefs();

    GameControllerConfig config_{};
    std::atomic<GameLifecycleState> state_{GameLifecycleState::kUnloaded};
    std::atomic<uint64_t> frameCount_{0};
    std::atomic<bool> renderRequested_{false};
    mutable std::mutex touchMutex_;

    bridge::jni_bridge::JniRuntime* runtime_ = nullptr;
    bridge::audio::IAudioBackend* audio_ = nullptr;
    bridge::jni_bridge::GameJniEntrypoints entrypoints_{};
    std::shared_ptr<bridge::jni_bridge::SandboxResourceRegistry> resourceRegistry_;
    std::shared_ptr<bridge::jni_bridge::TextInputBridge> textInputBridge_;
    std::shared_ptr<bridge::jni_bridge::ExitPromptBridge> exitPromptBridge_;
    std::shared_ptr<bridge::audio::SoundManagerRouter> soundRouter_;
    EventRingBuffer eventQueue_{};
    PlayControlLayoutApplier playControlLayout_{};
    PlayControlOffsets playControlOffsets_{};

    bridge::jni_bridge::jobject fontBufGlobal_ = nullptr;
    bridge::jni_bridge::jobject metaBufGlobal_ = nullptr;
    bridge::jni_bridge::jobject ringBufGlobal_ = nullptr;
    bridge::jni_bridge::jobject sensorGlobal_ = nullptr;

    std::vector<std::string> bootTrace_;
};

} // namespace inotia4::runtime

#endif // INOTIA4_RUNTIME_GAME_CONTROLLER_H_
