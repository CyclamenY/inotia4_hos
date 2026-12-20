#include "runtime/game_runtime_host.h"

#include <hilog/log.h>
#include <unistd.h>

#include <ctime>
#include <sstream>
#include <utility>

#include "bridge/bionic_compat/bionic_compat.h"
#include "bridge/bionic_compat/bionic_compat_core.h"
#include "bridge/gles_shim/gles_shim.h"
#include "bridge/jni_bridge/cresource_hooks.h"
#include "bridge/jni_bridge/ohos_font_rasterizer.h"

#undef LOG_DOMAIN
#undef LOG_TAG
#define LOG_DOMAIN 0x0000
#define LOG_TAG "Inotia4Runtime"

namespace inotia4::runtime {
namespace {

int32_t CurrentTimezoneOffsetMs() {
    std::time_t now = std::time(nullptr);
    std::tm localTm{};
    if (localtime_r(&now, &localTm) != nullptr) {
        return static_cast<int32_t>(localTm.tm_gmtoff * 1000L);
    }
    return 28800000;
}

} // namespace

GameRuntimeHost::~GameRuntimeHost() {
    ShutdownOnRenderThread();
}

void GameRuntimeHost::ConfigurePaths(std::string filesDir, std::string packageName) {
    std::lock_guard<std::mutex> lock(stateMutex_);
    filesDir_ = std::move(filesDir);
    if (!packageName.empty()) {
        packageName_ = std::move(packageName);
    }
    OH_LOG_INFO(LOG_APP, "Configured sandbox paths: filesDir=%{public}s pkg=%{public}s",
                filesDir_.c_str(), packageName_.c_str());
}

std::string GameRuntimeHost::LibgamePath() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (filesDir_.empty()) {
        return {};
    }
    return filesDir_ + "/libgame.so";
}

bool GameRuntimeHost::EnsureStartedOnRenderThread(int32_t width, int32_t height) {
    std::string filesDir;
    std::string packageName;
    bool alreadyLoaded = false;
    bool recreateSurface = false;
    bool applyPendingInsets = false;
    SafeInsets recreatedInsets{};
    bool activeState = false;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (loaded_) {
            alreadyLoaded = true;
            const auto state = controller_.State();
            activeState = (state == GameLifecycleState::kRunning || state == GameLifecycleState::kPaused);
            if (surfaceLostSinceBoot_ && activeState) {
                surfaceLostSinceBoot_ = false;
                recreateSurface = true;
                if (pendingSafeInsetsDirty_) {
                    pendingSafeInsetsDirty_ = false;
                    recreatedInsets = pendingSafeInsets_;
                    applyPendingInsets = true;
                }
            }
        } else {
            filesDir = filesDir_;
            packageName = packageName_;
        }
    }
    if (alreadyLoaded) {
        if (recreateSurface) {
            if (width > 0 && height > 0) {
                surfaceWidth_.store(width, std::memory_order_release);
                surfaceHeight_.store(height, std::memory_order_release);
            }
            if (applyPendingInsets) {
                controller_.SetSafeInsets(recreatedInsets);
            }
            controller_.OnSurfaceRecreated(width, height);
            controller_.OnResume();
            return true;
        }
        return activeState;
    }

    if (filesDir.empty()) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        lastError_ = "Sandbox filesDir is not configured";
        return false;
    }

    const std::string libPath = filesDir + "/libgame.so";
    if (access(libPath.c_str(), R_OK) != 0) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        lastError_ = "libgame.so not staged at " + libPath;
        OH_LOG_WARN(LOG_APP, "Skipping libgame boot: %{public}s", lastError_.c_str());
        return false;
    }

    // Explicitly do not load libHercules.so or invoke MainActivity.nativeHerculesInit.
    auto jni = bridge::jni_bridge::CreateHilogJniRuntime();
    auto audio = bridge::audio::CreateOhosAudioBackend();

    bridge::loader::SymbolRouter router;
    bridge::gles_shim::RegisterGlesShimSymbols(router);
    bridge::bionic_compat::RegisterBionicCompatSymbols(router);
    router.SetSelfExportLookup([this](std::string_view name) -> uintptr_t {
        return reinterpret_cast<uintptr_t>(loader_.FindSymbol(name));
    });
    router.SetSystemFallback(&bridge::loader::ResolveSystemSymbolDefault);

    auto pathResolver = std::make_shared<bridge::jni_bridge::SandboxResourceResolver>(
        bridge::jni_bridge::SandboxResourceConfig{filesDir, packageName});
    bridge::bionic_compat::SetSandboxPathTranslators(
        [pathResolver](std::string_view p) { return pathResolver->TranslateAndroidPath(p); },
        [pathResolver](std::string_view p) { return pathResolver->TranslateStatfsPath(p); });

    std::string loadError;
    if (!loader_.LoadFromFile(libPath, router, &loadError)) {
        bridge::bionic_compat::ClearSandboxPathTranslators();
        std::lock_guard<std::mutex> lock(stateMutex_);
        lastError_ = "ElfLoader failed: " + loadError;
        OH_LOG_ERROR(LOG_APP, "%{public}s", lastError_.c_str());
        return false;
    }

    OH_LOG_INFO(LOG_APP, "Loaded libgame.so at base=0x%{public}lx span=0x%{public}zx",
                static_cast<unsigned long>(loader_.BaseAddress()),
                loader_.MappedSize());

    surfaceWidth_.store(width, std::memory_order_release);
    surfaceHeight_.store(height, std::memory_order_release);

    jniRuntime_ = std::move(jni);
    audioBackend_ = std::move(audio);
    router_ = std::move(router);

    GameControllerConfig cfg;
    cfg.filesDir = filesDir;
    cfg.packageName = packageName;
    cfg.width = width;
    cfg.height = height;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        cfg.safeInsets = pendingSafeInsets_;
        pendingSafeInsetsDirty_ = false;
        controller_.SetPlayControlOffsets(pendingPlayControlOffsets_);
        pendingPlayControlOffsetsDirty_ = false;
    }
    cfg.fontBufferWidth = std::max<int32_t>(2048, width);
    cfg.fontBufferHeight = std::max<int32_t>(1024, height);
    cfg.tzRawOffsetMs = CurrentTimezoneOffsetMs();
    cfg.fontRasterizer = bridge::jni_bridge::CreateOhosFontRasterizer();

    std::string bootError;
    const bool ok = controller_.Boot(
        cfg,
        *jniRuntime_,
        *audioBackend_,
        [this](std::string_view sym) -> void* { return loader_.FindSymbol(sym); },
        [this](std::string* err) -> bool { return loader_.RunInitArray(err); },
        [](std::string_view step) {
            const std::string text(step);
            OH_LOG_INFO(LOG_APP, "[BOOT] %{public}s", text.c_str());
        },
        &bootError);

    if (!ok) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        lastError_ = "Boot failed: " + bootError;
        OH_LOG_ERROR(LOG_APP, "%{public}s", lastError_.c_str());
        controller_.OnDestroy();
        bridge::bionic_compat::ClearSandboxPathTranslators();
        loader_.Unload();
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        loaded_ = true;
        lastError_.clear();
    }
    cachedBootSteps_.store(controller_.BootTrace().size(), std::memory_order_release);
    cachedBaseAddress_.store(loader_.BaseAddress(), std::memory_order_release);
    OH_LOG_INFO(LOG_APP, "Inotia 4 runtime started (%{public}dx%{public}d, steps=%{public}zu)",
                width, height, controller_.BootTrace().size());
    return true;
}

bool GameRuntimeHost::TickFrameOnRenderThread() {
    if (!IsRunning()) {
        return false;
    }
    bool applyInsets = false;
    SafeInsets insets{};
    bool applyOffsets = false;
    PlayControlOffsets offsets{};
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (pendingSafeInsetsDirty_) {
            pendingSafeInsetsDirty_ = false;
            insets = pendingSafeInsets_;
            applyInsets = true;
        }
        if (pendingPlayControlOffsetsDirty_) {
            pendingPlayControlOffsetsDirty_ = false;
            offsets = pendingPlayControlOffsets_;
            applyOffsets = true;
        }
    }
    if (applyInsets) {
        controller_.SetSafeInsets(insets);
    }
    if (applyOffsets) {
        controller_.SetPlayControlOffsets(offsets);
    }
    return controller_.TickFrame();
}

bool GameRuntimeHost::ConsumeRenderRequested() {
    return controller_.ConsumeRenderRequested();
}

void GameRuntimeHost::RecordSwapPresentedOnRenderThread() {
    std::lock_guard<std::mutex> lock(metricsMutex_);
    swapMetrics_.RecordSwap(SteadyClock::now());
}

void GameRuntimeHost::ResetSwapMetricsWindow() {
    std::lock_guard<std::mutex> lock(metricsMutex_);
    swapMetrics_.ResetWindow();
}

void GameRuntimeHost::OnSurfaceChangedOnRenderThread(int32_t width, int32_t height) {
    if (width > 0 && height > 0) {
        surfaceWidth_.store(width, std::memory_order_release);
        surfaceHeight_.store(height, std::memory_order_release);
    }
    if (!IsRunning() && controller_.State() != GameLifecycleState::kPaused) {
        return;
    }
    controller_.OnSurfaceChanged(width, height);
}

void GameRuntimeHost::OnSurfaceDestroyedOnRenderThread() {
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (loaded_) {
            surfaceLostSinceBoot_ = true;
        }
    }
    OnPauseOnRenderThread();
}

void GameRuntimeHost::OnPauseOnRenderThread() {
    if (controller_.State() == GameLifecycleState::kRunning) {
        OH_LOG_INFO(LOG_APP, "GameRuntimeHost pausing");
        controller_.OnPause();
    }
    ResetSwapMetricsWindow();
}

void GameRuntimeHost::OnResumeOnRenderThread() {
    ResetSwapMetricsWindow();
    if (controller_.State() == GameLifecycleState::kPaused) {
        OH_LOG_INFO(LOG_APP, "GameRuntimeHost resuming");
        controller_.OnResume();
    }
}

void GameRuntimeHost::ShutdownOnRenderThread() {
    ResetSwapMetricsWindow();
    bool wasLoaded = false;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        wasLoaded = loaded_;
        loaded_ = false;
        surfaceLostSinceBoot_ = false;
    }
    if (wasLoaded || controller_.State() != GameLifecycleState::kUnloaded) {
        OH_LOG_INFO(LOG_APP, "GameRuntimeHost shutting down (frames=%{public}llu)",
                    static_cast<unsigned long long>(controller_.FrameCount()));
        controller_.OnDestroy();
    }
    bridge::bionic_compat::ClearSandboxPathTranslators();
    loader_.Unload();
    jniRuntime_.reset();
    audioBackend_.reset();
    cachedBootSteps_.store(0, std::memory_order_release);
    cachedBaseAddress_.store(0, std::memory_order_release);
}

bool GameRuntimeHost::PushTouchEvent(
    TouchAction action,
    int32_t x,
    int32_t y,
    uint8_t pointerId,
    uint8_t pointerCount) {
    int32_t scaledX = x;
    int32_t scaledY = y;
    ScaleScreenTouchToEventSpace(
        x,
        y,
        surfaceWidth_.load(std::memory_order_acquire),
        surfaceHeight_.load(std::memory_order_acquire),
        &scaledX,
        &scaledY);
    return controller_.PushTouchEvent(action, scaledX, scaledY, pointerId, pointerCount);
}

bool GameRuntimeHost::IsRunning() const {
    return controller_.State() == GameLifecycleState::kRunning;
}

void GameRuntimeHost::SetSafeInsets(const SafeInsets& insets) {
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        pendingSafeInsets_ = insets;
        pendingSafeInsetsDirty_ = true;
    }
    controller_.NotifyRenderRequested();
}

void GameRuntimeHost::SetPlayControlOffsets(const PlayControlOffsets& offsets) {
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        pendingPlayControlOffsets_ = ClampPlayControlOffsets(offsets);
        pendingPlayControlOffsetsDirty_ = true;
    }
    controller_.NotifyRenderRequested();
}

bool GameRuntimeHost::PushBackKeyEvent() {
    return controller_.PushBackKeyEvent();
}

bridge::jni_bridge::TextInputRequestSnapshot GameRuntimeHost::CurrentTextInputRequest() const {
    const auto bridge = controller_.TextInput();
    if (bridge == nullptr) {
        return bridge::jni_bridge::TextInputRequestSnapshot{};
    }
    return bridge->CurrentRequest();
}

bool GameRuntimeHost::SubmitTextInputResult(
    uint64_t requestId,
    bool confirmed,
    std::string_view utf8Text) {
    const auto bridge = controller_.TextInput();
    if (bridge == nullptr) {
        return false;
    }
    return bridge->SubmitResult(requestId, confirmed, utf8Text);
}

bridge::jni_bridge::ExitPromptSnapshot GameRuntimeHost::CurrentExitPrompt() const {
    const auto bridge = controller_.ExitPrompt();
    if (bridge == nullptr) {
        return bridge::jni_bridge::ExitPromptSnapshot{};
    }
    return bridge->CurrentPrompt();
}

bool GameRuntimeHost::SubmitExitPromptResult(uint64_t requestId, bool confirmed) {
    const auto bridge = controller_.ExitPrompt();
    if (bridge == nullptr) {
        return false;
    }
    return bridge->SubmitResult(requestId, confirmed);
}

std::string GameRuntimeHost::StatusSummary() const {
    const auto state = controller_.State();
    const uint64_t frames = controller_.FrameCount();
    const size_t steps = cachedBootSteps_.load(std::memory_order_acquire);
    const uintptr_t baseAddr = cachedBaseAddress_.load(std::memory_order_acquire);
    std::string errCopy;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        errCopy = lastError_;
    }
    SwapMetricsSnapshot swapSnap;
    {
        std::lock_guard<std::mutex> lock(metricsMutex_);
        swapSnap = swapMetrics_.Snapshot(SteadyClock::now());
    }
    std::ostringstream oss;
    oss << "state=" << GameLifecycleStateName(state)
        << " " << FormatSwapMetricsSummary(swapSnap)
        << " ticks=" << frames
        << " steps=" << steps;
    if (baseAddr != 0) {
        oss << " base=0x" << std::hex << baseAddr << std::dec;
    }
    if (!errCopy.empty()) {
        oss << " (" << errCopy << ")";
    }
    return oss.str();
}

} // namespace inotia4::runtime
