#include "runtime/game_controller.h"

#include <algorithm>
#include <sstream>
#include <utility>

#include "bridge/jni_bridge/cfont_hooks.h"
#include "bridge/jni_bridge/jni_inventory.h"
#include "bridge/jni_bridge/jni_types.h"
#include "bridge/jni_bridge/platform_hooks.h"

namespace inotia4::runtime {
namespace {

using bridge::jni_bridge::CoreJniSlot;
using bridge::jni_bridge::GetCoreJniSymbolName;
using bridge::jni_bridge::JNIEnv;
using bridge::jni_bridge::JniLogLevel;
using bridge::jni_bridge::JniRuntime;
using bridge::jni_bridge::SandboxResourceConfig;
using bridge::jni_bridge::SandboxResourceRegistry;
using bridge::jni_bridge::jfloat;
using bridge::jni_bridge::jfloatArray;
using bridge::jni_bridge::jint;
using bridge::jni_bridge::jintArray;
using bridge::jni_bridge::jobject;

void SetError(std::string* outError, const std::string& message) {
    if (outError != nullptr) {
        *outError = message;
    }
}

jobject PromoteAndReleaseLocal(JNIEnv* env, jobject localRef) {
    if (env == nullptr || localRef == nullptr) {
        return nullptr;
    }
    jobject globalRef = env->functions->NewGlobalRef(env, localRef);
    env->functions->DeleteLocalRef(env, localRef);
    return globalRef;
}

// Seeds JavaVM* and class/instance global refs inside libgame.so for offline-bypassed SDK
// modules (ActiveUser, HubBridge, InAppV4, Mercury). None of these init entrypoints perform
// network I/O; skipping them leaves module-local JavaVM* globals null, causing SIGSEGV when
// startClet() invokes CS_ActiveUserSetLogged().
void InitializeOfflineSdkJavaRefs(
    JniRuntime& runtime,
    const bridge::jni_bridge::SymbolLookupFn& symbolLookup) {
    if (!symbolLookup) {
        return;
    }
    JNIEnv* env = runtime.Env();
    if (env == nullptr) {
        return;
    }

    if (void* sym = symbolLookup("Java_com_com2us_peppermint_HubBridge_callCSHubInitialize")) {
        using Fn = void (*)(JNIEnv*, bridge::jni_bridge::jclass);
        auto cls = runtime.EnsureClass("com/com2us/peppermint/HubBridge");
        reinterpret_cast<Fn>(sym)(env, cls);
        env->functions->DeleteLocalRef(env, cls);
    }
    if (void* sym = symbolLookup("Java_com_com2us_module_activeuser_ActiveUser_jniInitialize")) {
        using Fn = void (*)(JNIEnv*, jobject, jobject);
        jobject activeUser = runtime.CreateInstance("com/com2us/module/activeuser/ActiveUser");
        jobject userAgree =
            runtime.CreateInstance("com/com2us/module/activeuser/useragree/UserAgreeManager");
        reinterpret_cast<Fn>(sym)(env, activeUser, userAgree);
        env->functions->DeleteLocalRef(env, activeUser);
        env->functions->DeleteLocalRef(env, userAgree);
    }
    if (void* sym = symbolLookup("Java_com_com2us_module_inappv4_InAppV4_jniInAppV4Initialize")) {
        using Fn = void (*)(JNIEnv*, bridge::jni_bridge::jclass, jobject);
        auto cls = runtime.EnsureClass("com/com2us/module/inappv4/InAppV4");
        jobject inApp = runtime.CreateInstance("com/com2us/module/inappv4/InAppV4");
        reinterpret_cast<Fn>(sym)(env, cls, inApp);
        env->functions->DeleteLocalRef(env, cls);
        env->functions->DeleteLocalRef(env, inApp);
    }
    if (void* sym = symbolLookup("Java_com_com2us_module_mercury_Mercury_nativeMercuryInitialize")) {
        using Fn = void (*)(JNIEnv*, jobject);
        jobject mercury = runtime.CreateInstance("com/com2us/module/mercury/Mercury");
        reinterpret_cast<Fn>(sym)(env, mercury);
        env->functions->DeleteLocalRef(env, mercury);
    }
}

SafeInsets ClampSafeInsets(const SafeInsets& insets) {
    return SafeInsets{
        std::max<int32_t>(0, insets.left),
        std::max<int32_t>(0, insets.top),
        std::max<int32_t>(0, insets.right),
        std::max<int32_t>(0, insets.bottom),
    };
}

} // namespace

const char* GameLifecycleStateName(GameLifecycleState state) {
    switch (state) {
        case GameLifecycleState::kUnloaded: return "Unloaded";
        case GameLifecycleState::kRunning: return "Running";
        case GameLifecycleState::kPaused: return "Paused";
        case GameLifecycleState::kDestroyed: return "Destroyed";
        case GameLifecycleState::kFailed: return "Failed";
        default: return "Unknown";
    }
}

GameController::GameController()
    : textInputBridge_(std::make_shared<bridge::jni_bridge::TextInputBridge>(
          [this]() { NotifyRenderRequested(); })),
      exitPromptBridge_(std::make_shared<bridge::jni_bridge::ExitPromptBridge>(
          [this]() { NotifyRenderRequested(); })),
      soundRouter_(std::make_shared<bridge::audio::SoundManagerRouter>()) {}

GameController::~GameController() {
    OnDestroy();
}

void GameController::RecordStep(std::string_view step, const TraceCallback& cb) {
    bootTrace_.emplace_back(step);
    if (cb) {
        cb(step);
    }
}

void GameController::ReleaseGlobalRefs() {
    if (runtime_ == nullptr) {
        fontBufGlobal_ = nullptr;
        metaBufGlobal_ = nullptr;
        ringBufGlobal_ = nullptr;
        sensorGlobal_ = nullptr;
        return;
    }
    JNIEnv* env = runtime_->Env();
    auto release = [env](jobject& ref) {
        if (ref != nullptr) {
            env->functions->DeleteGlobalRef(env, ref);
            ref = nullptr;
        }
    };
    release(fontBufGlobal_);
    release(metaBufGlobal_);
    release(ringBufGlobal_);
    release(sensorGlobal_);
}

bool GameController::Boot(
    const GameControllerConfig& config,
    JniRuntime& runtime,
    bridge::audio::IAudioBackend& audioBackend,
    const bridge::jni_bridge::SymbolLookupFn& symbolLookup,
    const InitArrayFn& runInitArrayFn,
    TraceCallback traceCallback,
    std::string* outError) {
    if (state_ == GameLifecycleState::kRunning || state_ == GameLifecycleState::kPaused) {
        OnDestroy();
    }

    config_ = config;
    if (config_.packageName.empty()) {
        config_.packageName = "com.cyclameny.inotia4";
    }
    if (config_.width <= 0) config_.width = 1280;
    if (config_.height <= 0) config_.height = 720;
    if (config_.fontBufferWidth <= 0) config_.fontBufferWidth = 512;
    if (config_.fontBufferHeight <= 0) config_.fontBufferHeight = 512;

    runtime_ = &runtime;
    audio_ = &audioBackend;
    frameCount_ = 0;
    renderRequested_.store(false, std::memory_order_release);
    bootTrace_.clear();

    SandboxResourceConfig resConfig;
    resConfig.filesDir = config_.filesDir;
    resConfig.packageName = config_.packageName;
    resourceRegistry_ = std::make_shared<SandboxResourceRegistry>(resConfig);
    RegisterSandboxJniHooks(runtime, resourceRegistry_);

    textInputBridge_->Reset();
    exitPromptBridge_->Reset();
    soundRouter_->Configure(
        &audioBackend,
        [reg = resourceRegistry_](std::string_view virtualPath) {
            return reg->Resolver().ResolveAssetPath(virtualPath);
        });

    bridge::jni_bridge::PlatformJniCallbacks platformCallbacks;
    platformCallbacks.onRequestRender = [this]() { NotifyRenderRequested(); };
    platformCallbacks.symbolLookup = symbolLookup;
    platformCallbacks.resourceRegistry = resourceRegistry_;
    platformCallbacks.textInput = textInputBridge_;
    platformCallbacks.exitPrompt = exitPromptBridge_;
    platformCallbacks.audioBackend = &audioBackend;
    platformCallbacks.soundRouter = soundRouter_;
    bridge::jni_bridge::RegisterPlatformJniHooks(runtime, std::move(platformCallbacks));

    // Pre-allocate the shared font pixel buffer and register CFont / CSGLFont JNI
    // hooks before CWrapper.nativeInitialize caches their jmethodIDs.
    JNIEnv* env = runtime.Env();
    const jint fontPixelCount = config_.fontBufferWidth * config_.fontBufferHeight;
    jintArray localFontBuf = env->functions->NewIntArray(env, fontPixelCount);
    fontBufGlobal_ = PromoteAndReleaseLocal(env, localFontBuf);
    bridge::jni_bridge::RegisterCFontHooks(
        runtime,
        fontBufGlobal_,
        config_.fontBufferWidth,
        config_.fontBufferHeight,
        config_.fontRasterizer);

    auto failBoot = [&](const std::string& msg) {
        if (soundRouter_) {
            soundRouter_->Detach();
        }
        ReleaseGlobalRefs();
        state_ = GameLifecycleState::kFailed;
        SetError(outError, msg);
        return false;
    };

    if (!audioBackend.Initialize()) {
        return failBoot("Audio backend Initialize() failed");
    }
    RecordStep("AudioBackend.Initialize", traceCallback);

    const size_t boundCount = entrypoints_.Bind(symbolLookup);
    {
        std::ostringstream oss;
        oss << "Bound core JNI symbols: " << boundCount << "/"
            << bridge::jni_bridge::kCoreJniEntryCount;
        runtime.EmitLog(JniLogLevel::kInfo, oss.str());
    }
    if (!entrypoints_.IsBound(GetCoreJniSymbolName(CoreJniSlot::kJniOnLoad)) ||
        !entrypoints_.IsBound(GetCoreJniSymbolName(CoreJniSlot::kKernelProcess))) {
        return failBoot("Missing critical core JNI symbols (JNI_OnLoad or nativeProcess)");
    }

    if (runInitArrayFn) {
        std::string initErr;
        if (!runInitArrayFn(&initErr)) {
            return failBoot(initErr.empty() ? "DT_INIT_ARRAY failed" : initErr);
        }
    }
    RecordStep("RunInitArray", traceCallback);

    const jint jniVersion = entrypoints_.JniOnLoad(runtime);
    if (jniVersion <= 0) {
        return failBoot("JNI_OnLoad returned error");
    }
    RecordStep("JNI_OnLoad", traceCallback);

    entrypoints_.CWrapperNativeSetClass(runtime);
    RecordStep("CWrapper.nativeSetClass", traceCallback);

    for (const char* wrapperClass : kWrapperClassNames) {
        entrypoints_.CWrapperNativeInitialize(runtime, wrapperClass);
        RecordStep(std::string("CWrapper.nativeInitialize:") + wrapperClass, traceCallback);
    }

    entrypoints_.CWrapperDataNativeInitialize(runtime, config_.tzRawOffsetMs);
    RecordStep("CWrapperData.nativeInitialize", traceCallback);

    entrypoints_.CWrapperDataNativeSetScreenSize(
        runtime,
        config_.width,
        config_.height,
        config_.width,
        config_.height,
        config_.width,
        config_.height);
    RecordStep("CWrapperData.nativeSetScreenSize", traceCallback);

    entrypoints_.CCommonApiNativeInitialize(runtime);
    RecordStep("CCommonAPI.nativeInitialize", traceCallback);

    entrypoints_.CFontNativeFontInitialize(
        runtime,
        reinterpret_cast<jintArray>(fontBufGlobal_),
        config_.fontBufferWidth,
        config_.fontBufferHeight,
        0);
    RecordStep("CFont.nativeFontInitialize", traceCallback);

    jobject localMetaBuf = runtime.CreateOwnedDirectByteBuffer(kEventMetaBufferSize);
    jobject localRingBuf = runtime.CreateOwnedDirectByteBuffer(kEventRingBufferSize);
    void* metaPtr = env->functions->GetDirectBufferAddress(env, localMetaBuf);
    void* ringPtr = env->functions->GetDirectBufferAddress(env, localRingBuf);
    if (!eventQueue_.Attach(metaPtr, kEventMetaBufferSize, ringPtr, kEventRingBufferSize)) {
        env->functions->DeleteLocalRef(env, localMetaBuf);
        env->functions->DeleteLocalRef(env, localRingBuf);
        ReleaseGlobalRefs();
        state_ = GameLifecycleState::kFailed;
        SetError(outError, "Failed to attach EventRingBuffer to DirectByteBuffers");
        return false;
    }
    metaBufGlobal_ = PromoteAndReleaseLocal(env, localMetaBuf);
    ringBufGlobal_ = PromoteAndReleaseLocal(env, localRingBuf);
    entrypoints_.CEventHandlerNativeEventHandlerInitialize(
        runtime,
        metaBufGlobal_,
        ringBufGlobal_,
        kEventElementSize,
        kEventRingCapacity);
    RecordStep("CEventHandler.nativeEventHandlerInitialize", traceCallback);

    jfloatArray localSensor = env->functions->NewFloatArray(env, 3);
    const jfloat zeroSensor[3] = {0.0f, 0.0f, 0.0f};
    env->functions->SetFloatArrayRegion(env, localSensor, 0, 3, zeroSensor);
    sensorGlobal_ = PromoteAndReleaseLocal(env, localSensor);
    entrypoints_.CSensorNativeSensorInitialize(
        runtime, reinterpret_cast<jfloatArray>(sensorGlobal_));
    RecordStep("CSensor.nativeSensorInitialize", traceCallback);

    config_.safeInsets = ClampSafeInsets(config_.safeInsets);
    entrypoints_.CWrapperKernelNativeSetSafeInsets(
        runtime,
        config_.safeInsets.left,
        config_.safeInsets.top,
        config_.safeInsets.right,
        config_.safeInsets.bottom);
    RecordStep("CWrapperKernel.nativeSetSafeInsets", traceCallback);

    entrypoints_.CWrapperKernelNativeReapplyScreenSize(runtime, config_.width, config_.height);
    RecordStep("CWrapperKernel.nativeReapplyScreenSize", traceCallback);

    InitializeOfflineSdkJavaRefs(runtime, symbolLookup);

    entrypoints_.CWrapperKernelNativeStart(runtime);
    RecordStep("CWrapperKernel.nativeStart", traceCallback);

    entrypoints_.CWrapperKernelNativeStartClet(runtime);
    RecordStep("CWrapperKernel.nativeStartClet", traceCallback);

    playControlLayout_.Bind(symbolLookup);

    state_ = GameLifecycleState::kRunning;
    return true;
}

bool GameController::TickFrame() {
    if (state_.load(std::memory_order_acquire) != GameLifecycleState::kRunning || runtime_ == nullptr) {
        return false;
    }
    if (textInputBridge_ != nullptr) {
        textInputBridge_->DrainPendingCallbacks(*runtime_, entrypoints_);
    }
    if (exitPromptBridge_ != nullptr) {
        exitPromptBridge_->DrainPendingCallbacks(*runtime_, entrypoints_);
    }
    if (audio_ != nullptr) {
        audio_->Tick();
    }
    playControlLayout_.Apply(playControlOffsets_);
    entrypoints_.CWrapperKernelNativeProcess(*runtime_);
    frameCount_.fetch_add(1, std::memory_order_relaxed);
    return true;
}

void GameController::NotifyRenderRequested() {
    renderRequested_.store(true, std::memory_order_release);
}

bool GameController::ConsumeRenderRequested() {
    return renderRequested_.exchange(false, std::memory_order_acq_rel);
}

void GameController::SetPlayControlOffsets(const PlayControlOffsets& offsets) {
    playControlOffsets_ = ClampPlayControlOffsets(offsets);
    NotifyRenderRequested();
}

void GameController::SetSafeInsets(const SafeInsets& insets) {
    const SafeInsets clamped = ClampSafeInsets(insets);
    if (clamped.left == config_.safeInsets.left &&
        clamped.top == config_.safeInsets.top &&
        clamped.right == config_.safeInsets.right &&
        clamped.bottom == config_.safeInsets.bottom) {
        return;
    }
    config_.safeInsets = clamped;
    if ((state_ == GameLifecycleState::kRunning || state_ == GameLifecycleState::kPaused) &&
        runtime_ != nullptr) {
        entrypoints_.CWrapperKernelNativeSetSafeInsets(
            *runtime_,
            config_.safeInsets.left,
            config_.safeInsets.top,
            config_.safeInsets.right,
            config_.safeInsets.bottom);
        entrypoints_.CWrapperKernelNativeReapplyScreenSize(*runtime_, config_.width, config_.height);
        entrypoints_.CWrapperKernelNativeOnScreenSizeChanged(*runtime_);
        NotifyRenderRequested();
    }
}

void GameController::OnSurfaceChanged(int32_t width, int32_t height) {
    if (width <= 0 || height <= 0) {
        return;
    }
    config_.width = width;
    config_.height = height;
    if ((state_ == GameLifecycleState::kRunning || state_ == GameLifecycleState::kPaused) &&
        runtime_ != nullptr) {
        entrypoints_.CWrapperDataNativeSetScreenSize(
            *runtime_, width, height, width, height, width, height);
        entrypoints_.CWrapperKernelNativeSetSafeInsets(
            *runtime_,
            config_.safeInsets.left,
            config_.safeInsets.top,
            config_.safeInsets.right,
            config_.safeInsets.bottom);
        entrypoints_.CWrapperKernelNativeReapplyScreenSize(*runtime_, width, height);
        entrypoints_.CWrapperKernelNativeOnScreenSizeChanged(*runtime_);
    }
}

void GameController::OnSurfaceRecreated(int32_t width, int32_t height) {
    if (width > 0 && height > 0) {
        config_.width = width;
        config_.height = height;
    }
    if ((state_ == GameLifecycleState::kRunning || state_ == GameLifecycleState::kPaused) &&
        runtime_ != nullptr) {
        entrypoints_.CWrapperKernelNativeSurfaceRecreated(*runtime_);
        entrypoints_.CWrapperDataNativeSetScreenSize(
            *runtime_, config_.width, config_.height, config_.width, config_.height,
            config_.width, config_.height);
        entrypoints_.CWrapperKernelNativeSetSafeInsets(
            *runtime_,
            config_.safeInsets.left,
            config_.safeInsets.top,
            config_.safeInsets.right,
            config_.safeInsets.bottom);
        entrypoints_.CWrapperKernelNativeReapplyScreenSize(*runtime_, config_.width, config_.height);
        NotifyRenderRequested();
    }
}

void GameController::OnPause() {
    if (state_ != GameLifecycleState::kRunning || runtime_ == nullptr) {
        return;
    }
    entrypoints_.CWrapperKernelNativePause(*runtime_);
    entrypoints_.CWrapperKernelNativePauseClet(*runtime_);
    if (audio_ != nullptr) {
        audio_->PauseAll();
    }
    state_ = GameLifecycleState::kPaused;
}

void GameController::OnResume() {
    if (state_ != GameLifecycleState::kPaused || runtime_ == nullptr) {
        return;
    }
    entrypoints_.CWrapperKernelNativeResume(*runtime_);
    entrypoints_.CWrapperKernelNativeResumeClet(*runtime_);
    if (audio_ != nullptr) {
        audio_->ResumeAll();
    }
    state_ = GameLifecycleState::kRunning;
    NotifyRenderRequested();
}

void GameController::OnDestroy() {
    const GameLifecycleState prevState = state_.exchange(
        GameLifecycleState::kDestroyed, std::memory_order_acq_rel);

    // Detach the event queue under touchMutex_ before tearing down global ByteBuffer refs so
    // concurrent ArkTS touch callbacks cannot write into freed ring/meta backing storage.
    {
        std::lock_guard<std::mutex> touchLock(touchMutex_);
        eventQueue_.Detach();
    }

    if (prevState == GameLifecycleState::kUnloaded || prevState == GameLifecycleState::kDestroyed) {
        ReleaseGlobalRefs();
        if (resourceRegistry_) {
            resourceRegistry_->CloseAll();
        }
        return;
    }

    if (runtime_ != nullptr && prevState != GameLifecycleState::kFailed) {
        entrypoints_.CEventHandlerNativeRemoveAll(*runtime_);
        entrypoints_.CWrapperKernelNativeDestroyClet(*runtime_);
        entrypoints_.CWrapperKernelNativeDestroy(*runtime_);
        entrypoints_.CCommonApiNativeUninitialize(*runtime_);
        entrypoints_.CWrapperDataNativeFinalize(*runtime_);
    }

    ReleaseGlobalRefs();
    playControlLayout_.Reset();
    if (soundRouter_) {
        soundRouter_->Detach();
    }
    if (resourceRegistry_) {
        resourceRegistry_->CloseAll();
    }
    if (audio_ != nullptr) {
        audio_->Shutdown();
    }
    runtime_ = nullptr;
    audio_ = nullptr;
}

bool GameController::PushTouchEvent(
    TouchAction action,
    int32_t x,
    int32_t y,
    uint8_t pointerId,
    uint8_t pointerCount) {
    std::lock_guard<std::mutex> touchLock(touchMutex_);
    if (state_.load(std::memory_order_acquire) != GameLifecycleState::kRunning) {
        return false;
    }
    return eventQueue_.PushTouchEvent(action, x, y, pointerId, pointerCount);
}

bool GameController::PushKeyEvent(KeyAction action, int32_t androidKeyCode) {
    std::lock_guard<std::mutex> touchLock(touchMutex_);
    if (state_.load(std::memory_order_acquire) != GameLifecycleState::kRunning) {
        return false;
    }
    if (!eventQueue_.PushKeyEvent(action, androidKeyCode)) {
        return false;
    }
    NotifyRenderRequested();
    return true;
}

bool GameController::PushBackKeyEvent() {
    std::lock_guard<std::mutex> touchLock(touchMutex_);
    if (state_.load(std::memory_order_acquire) != GameLifecycleState::kRunning) {
        return false;
    }
    if (eventQueue_.PendingCount() + 2 > kEventRingCapacity - 1) {
        return false;
    }
    const bool downOk = eventQueue_.PushKeyEvent(KeyAction::kDown, kAndroidKeyCodeBack);
    const bool upOk = downOk && eventQueue_.PushKeyEvent(KeyAction::kUp, kAndroidKeyCodeBack);
    if (upOk) {
        NotifyRenderRequested();
    }
    return upOk;
}

} // namespace inotia4::runtime
