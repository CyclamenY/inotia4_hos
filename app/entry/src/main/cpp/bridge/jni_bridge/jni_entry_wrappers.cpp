#include "bridge/jni_bridge/jni_entry_wrappers.h"

#include <sstream>
#include <string>

namespace inotia4::bridge::jni_bridge {
namespace {

class ScopedLocalRef {
public:
    ScopedLocalRef(JNIEnv* env, jobject ref) : env_(env), ref_(ref) {}
    ~ScopedLocalRef() {
        if (env_ != nullptr && ref_ != nullptr) {
            env_->functions->DeleteLocalRef(env_, ref_);
        }
    }
    ScopedLocalRef(const ScopedLocalRef&) = delete;
    ScopedLocalRef& operator=(const ScopedLocalRef&) = delete;

    jobject Get() const { return ref_; }
    jclass AsClass() const { return reinterpret_cast<jclass>(ref_); }
    jstring AsString() const { return reinterpret_cast<jstring>(ref_); }

private:
    JNIEnv* env_;
    jobject ref_;
};

} // namespace

size_t GameJniEntrypoints::Bind(const SymbolLookupFn& lookup) {
    boundSymbols_.clear();
    if (!lookup) {
        return 0;
    }
    size_t count = 0;
    const auto* entries = GetCoreJniEntries(&count);
    for (size_t i = 0; i < count; ++i) {
        if (void* addr = lookup(entries[i].symbolName)) {
            boundSymbols_.emplace(entries[i].symbolName, addr);
        }
    }
    return boundSymbols_.size();
}

bool GameJniEntrypoints::IsBound(std::string_view symbolName) const {
    return boundSymbols_.find(symbolName) != boundSymbols_.end();
}

void* GameJniEntrypoints::LookupBound(JniRuntime& runtime, CoreJniSlot slot) const {
    const std::string_view symbolName = GetCoreJniSymbolName(slot);
    auto it = boundSymbols_.find(symbolName);
    if (it != boundSymbols_.end() && it->second != nullptr) {
        return it->second;
    }
    std::ostringstream oss;
    oss << "[MISSING_CORE_JNI] symbol=" << symbolName;
    runtime.EmitLog(JniLogLevel::kWarn, oss.str());
    return nullptr;
}

void GameJniEntrypoints::CallStaticVoid0(
    JniRuntime& runtime,
    CoreJniSlot slot,
    std::string_view className) const {
    using Fn = void (*)(JNIEnv*, jclass);
    auto fn = reinterpret_cast<Fn>(LookupBound(runtime, slot));
    if (fn == nullptr) {
        return;
    }
    ScopedLocalRef cls(runtime.Env(), runtime.EnsureClass(className));
    fn(runtime.Env(), cls.AsClass());
}

void GameJniEntrypoints::CallInstanceVoid0(
    JniRuntime& runtime,
    CoreJniSlot slot,
    std::string_view className) const {
    using Fn = void (*)(JNIEnv*, jobject);
    auto fn = reinterpret_cast<Fn>(LookupBound(runtime, slot));
    if (fn == nullptr) {
        return;
    }
    ScopedLocalRef obj(runtime.Env(), runtime.CreateInstance(className));
    fn(runtime.Env(), obj.Get());
}

void GameJniEntrypoints::CallInstanceVoidString(
    JniRuntime& runtime,
    CoreJniSlot slot,
    std::string_view className,
    std::string_view value) const {
    using Fn = void (*)(JNIEnv*, jobject, jstring);
    auto fn = reinterpret_cast<Fn>(LookupBound(runtime, slot));
    if (fn == nullptr) {
        return;
    }
    const std::string valueCopy(value);
    ScopedLocalRef obj(runtime.Env(), runtime.CreateInstance(className));
    ScopedLocalRef str(
        runtime.Env(),
        runtime.Env()->functions->NewStringUTF(runtime.Env(), valueCopy.c_str()));
    fn(runtime.Env(), obj.Get(), str.AsString());
}

std::string DotToInternalClassName(std::string_view dottedName) {
    std::string out(dottedName);
    for (char& ch : out) {
        if (ch == '.') {
            ch = '/';
        }
    }
    return out;
}

std::string ResolveTargetWrapperClass(std::string_view className) {
    return className.empty()
        ? std::string("com/com2us/wrapper/kernel/CWrapper")
        : DotToInternalClassName(className);
}

jint GameJniEntrypoints::JniOnLoad(JniRuntime& runtime, void* reserved) const {
    using Fn = jint (*)(JavaVM*, void*);
    auto fn = reinterpret_cast<Fn>(LookupBound(runtime, CoreJniSlot::kJniOnLoad));
    if (fn == nullptr) {
        return 0;
    }
    return fn(runtime.Vm(), reserved);
}

jint GameJniEntrypoints::MainActivityNativeUseFmod(JniRuntime& runtime) const {
    using Fn = jint (*)(JNIEnv*, jobject);
    auto fn = reinterpret_cast<Fn>(LookupBound(runtime, CoreJniSlot::kMainActivityUseFmod));
    if (fn == nullptr) {
        return 0;
    }
    ScopedLocalRef activity(
        runtime.Env(),
        runtime.CreateInstance("com/com2us/inotia4/normal/freefull/google/global/android/common/MainActivity"));
    return fn(runtime.Env(), activity.Get());
}

void GameJniEntrypoints::CWrapperNativeSetClass(JniRuntime& runtime) const {
    CallStaticVoid0(runtime, CoreJniSlot::kCWrapperSetClass, "com/com2us/wrapper/kernel/CWrapper");
}

void GameJniEntrypoints::CWrapperNativeInitialize(
    JniRuntime& runtime,
    std::string_view className) const {
    const std::string targetClass = ResolveTargetWrapperClass(className);
    CallInstanceVoidString(runtime, CoreJniSlot::kCWrapperInitialize, targetClass, className);
}

void GameJniEntrypoints::CWrapperNativeFinalize(
    JniRuntime& runtime,
    std::string_view className) const {
    const std::string targetClass = ResolveTargetWrapperClass(className);
    CallInstanceVoidString(runtime, CoreJniSlot::kCWrapperFinalize, targetClass, className);
}

void GameJniEntrypoints::CWrapperDataNativeInitialize(
    JniRuntime& runtime,
    jint tzRawOffsetMs) const {
    using Fn = void (*)(JNIEnv*, jobject, jint);
    auto fn = reinterpret_cast<Fn>(LookupBound(runtime, CoreJniSlot::kCWrapperDataInitialize));
    if (fn == nullptr) {
        return;
    }
    ScopedLocalRef dataObj(runtime.Env(), runtime.CreateInstance("com/com2us/wrapper/kernel/CWrapperData"));
    fn(runtime.Env(), dataObj.Get(), tzRawOffsetMs);
}

void GameJniEntrypoints::CWrapperDataNativeSetScreenSize(
    JniRuntime& runtime,
    jint width,
    jint height,
    jint safeWidth,
    jint safeHeight,
    jint logicalWidth,
    jint logicalHeight) const {
    using Fn = void (*)(JNIEnv*, jobject, jint, jint, jint, jint, jint, jint);
    auto fn = reinterpret_cast<Fn>(LookupBound(runtime, CoreJniSlot::kCWrapperDataSetScreenSize));
    if (fn == nullptr) {
        return;
    }
    ScopedLocalRef dataObj(runtime.Env(), runtime.CreateInstance("com/com2us/wrapper/kernel/CWrapperData"));
    fn(runtime.Env(), dataObj.Get(), width, height, safeWidth, safeHeight, logicalWidth, logicalHeight);
}

void GameJniEntrypoints::CWrapperDataNativeFinalize(JniRuntime& runtime) const {
    CallInstanceVoid0(runtime, CoreJniSlot::kCWrapperDataFinalize, "com/com2us/wrapper/kernel/CWrapperData");
}

void GameJniEntrypoints::CCommonApiNativeInitialize(JniRuntime& runtime) const {
    CallStaticVoid0(runtime, CoreJniSlot::kCCommonApiInitialize, "com/com2us/wrapper/common/CCommonAPI");
}

void GameJniEntrypoints::CCommonApiNativeUninitialize(JniRuntime& runtime) const {
    CallStaticVoid0(runtime, CoreJniSlot::kCCommonApiUninitialize, "com/com2us/wrapper/common/CCommonAPI");
}

void GameJniEntrypoints::CFontNativeFontInitialize(
    JniRuntime& runtime,
    jintArray pixelBuf,
    jint width,
    jint height,
    jint flag) const {
    using Fn = void (*)(JNIEnv*, jobject, jintArray, jint, jint, jint);
    auto fn = reinterpret_cast<Fn>(LookupBound(runtime, CoreJniSlot::kCFontInitialize));
    if (fn == nullptr) {
        return;
    }
    ScopedLocalRef fontObj(runtime.Env(), runtime.CreateInstance("com/com2us/wrapper/font/CFont"));
    fn(runtime.Env(), fontObj.Get(), pixelBuf, width, height, flag);
}

void GameJniEntrypoints::CEventHandlerNativeEventHandlerInitialize(
    JniRuntime& runtime,
    jobject metaBuf,
    jobject ringBuf,
    jint elemSize,
    jint capacity) const {
    using Fn = void (*)(JNIEnv*, jobject, jobject, jobject, jint, jint);
    auto fn = reinterpret_cast<Fn>(LookupBound(runtime, CoreJniSlot::kCEventHandlerInitialize));
    if (fn == nullptr) {
        return;
    }
    ScopedLocalRef handlerObj(runtime.Env(), runtime.CreateInstance("com/com2us/wrapper/kernel/CEventHandler"));
    fn(runtime.Env(), handlerObj.Get(), metaBuf, ringBuf, elemSize, capacity);
}

void GameJniEntrypoints::CEventHandlerNativeRemoveAll(JniRuntime& runtime) const {
    CallInstanceVoid0(
        runtime, CoreJniSlot::kCEventHandlerRemoveAll, "com/com2us/wrapper/kernel/CEventHandler");
}

void GameJniEntrypoints::CSensorNativeSensorInitialize(
    JniRuntime& runtime,
    jfloatArray values) const {
    using Fn = void (*)(JNIEnv*, jobject, jfloatArray);
    auto fn = reinterpret_cast<Fn>(LookupBound(runtime, CoreJniSlot::kCSensorInitialize));
    if (fn == nullptr) {
        return;
    }
    ScopedLocalRef sensorObj(runtime.Env(), runtime.CreateInstance("com/com2us/wrapper/sensor/CSensor"));
    fn(runtime.Env(), sensorObj.Get(), values);
}

void GameJniEntrypoints::CWrapperKernelNativeStart(JniRuntime& runtime) const {
    CallStaticVoid0(runtime, CoreJniSlot::kKernelStart, "com/com2us/wrapper/kernel/CWrapperKernel");
}

void GameJniEntrypoints::CWrapperKernelNativeStartClet(JniRuntime& runtime) const {
    CallStaticVoid0(runtime, CoreJniSlot::kKernelStartClet, "com/com2us/wrapper/kernel/CWrapperKernel");
}

void GameJniEntrypoints::CWrapperKernelNativeProcess(JniRuntime& runtime) const {
    CallStaticVoid0(runtime, CoreJniSlot::kKernelProcess, "com/com2us/wrapper/kernel/CWrapperKernel");
}

void GameJniEntrypoints::CWrapperKernelNativeCheckQueueEvent(JniRuntime& runtime) const {
    CallStaticVoid0(runtime, CoreJniSlot::kKernelCheckQueueEvent, "com/com2us/wrapper/kernel/CWrapperKernel");
}

void GameJniEntrypoints::CWrapperKernelNativeOnScreenSizeChanged(JniRuntime& runtime) const {
    CallStaticVoid0(runtime, CoreJniSlot::kKernelOnScreenSizeChanged, "com/com2us/wrapper/kernel/CWrapperKernel");
}

void GameJniEntrypoints::CWrapperKernelNativeReapplyScreenSize(
    JniRuntime& runtime,
    jint width,
    jint height) const {
    using Fn = void (*)(JNIEnv*, jclass, jint, jint);
    auto fn = reinterpret_cast<Fn>(LookupBound(runtime, CoreJniSlot::kKernelReapplyScreenSize));
    if (fn == nullptr) {
        return;
    }
    ScopedLocalRef cls(runtime.Env(), runtime.EnsureClass("com/com2us/wrapper/kernel/CWrapperKernel"));
    fn(runtime.Env(), cls.AsClass(), width, height);
}

void GameJniEntrypoints::CWrapperKernelNativeSetSafeInsets(
    JniRuntime& runtime,
    jint left,
    jint top,
    jint right,
    jint bottom) const {
    using Fn = void (*)(JNIEnv*, jclass, jint, jint, jint, jint);
    auto fn = reinterpret_cast<Fn>(LookupBound(runtime, CoreJniSlot::kKernelSetSafeInsets));
    if (fn == nullptr) {
        return;
    }
    ScopedLocalRef cls(runtime.Env(), runtime.EnsureClass("com/com2us/wrapper/kernel/CWrapperKernel"));
    fn(runtime.Env(), cls.AsClass(), left, top, right, bottom);
}

void GameJniEntrypoints::CWrapperKernelNativeSurfaceRecreated(JniRuntime& runtime) const {
    CallStaticVoid0(runtime, CoreJniSlot::kKernelSurfaceRecreated, "com/com2us/wrapper/kernel/CWrapperKernel");
}

void GameJniEntrypoints::CWrapperKernelNativePause(JniRuntime& runtime) const {
    CallStaticVoid0(runtime, CoreJniSlot::kKernelPause, "com/com2us/wrapper/kernel/CWrapperKernel");
}

void GameJniEntrypoints::CWrapperKernelNativePauseClet(JniRuntime& runtime) const {
    CallStaticVoid0(runtime, CoreJniSlot::kKernelPauseClet, "com/com2us/wrapper/kernel/CWrapperKernel");
}

void GameJniEntrypoints::CWrapperKernelNativeResume(JniRuntime& runtime) const {
    CallStaticVoid0(runtime, CoreJniSlot::kKernelResume, "com/com2us/wrapper/kernel/CWrapperKernel");
}

void GameJniEntrypoints::CWrapperKernelNativeResumeClet(JniRuntime& runtime) const {
    CallStaticVoid0(runtime, CoreJniSlot::kKernelResumeClet, "com/com2us/wrapper/kernel/CWrapperKernel");
}

void GameJniEntrypoints::CWrapperKernelNativeDestroy(JniRuntime& runtime) const {
    CallStaticVoid0(runtime, CoreJniSlot::kKernelDestroy, "com/com2us/wrapper/kernel/CWrapperKernel");
}

void GameJniEntrypoints::CWrapperKernelNativeDestroyClet(JniRuntime& runtime) const {
    CallStaticVoid0(runtime, CoreJniSlot::kKernelDestroyClet, "com/com2us/wrapper/kernel/CWrapperKernel");
}

void GameJniEntrypoints::WrapperUserDefinedNativeExitCB(JniRuntime& runtime) const {
    CallStaticVoid0(
        runtime, CoreJniSlot::kWrapperUserDefinedExitCB, "com/com2us/wrapper/WrapperUserDefined");
}

void GameJniEntrypoints::CTextInputNativeCallback(
    JniRuntime& runtime,
    jint resultCode,
    jint inputFlags) const {
    using Fn = void (*)(JNIEnv*, jobject, jint, jint);
    auto fn = reinterpret_cast<Fn>(LookupBound(runtime, CoreJniSlot::kCTextInputCallback));
    if (fn == nullptr) {
        return;
    }
    ScopedLocalRef obj(runtime.Env(), runtime.CreateInstance("com/com2us/wrapper/ui/CTextInput"));
    fn(runtime.Env(), obj.Get(), resultCode, inputFlags);
}

void GameJniEntrypoints::CUserInputNativeCallback(
    JniRuntime& runtime,
    jbyteArray data) const {
    using Fn = void (*)(JNIEnv*, jobject, jbyteArray);
    auto fn = reinterpret_cast<Fn>(LookupBound(runtime, CoreJniSlot::kCUserInputCallback));
    if (fn == nullptr) {
        return;
    }
    ScopedLocalRef obj(runtime.Env(), runtime.CreateInstance("com/com2us/wrapper/ui/CUserInput"));
    fn(runtime.Env(), obj.Get(), data);
}

bool GameJniEntrypoints::BypassSdkEntry(
    JniRuntime& runtime,
    std::string_view symbolName,
    jboolean* outBoolResult,
    jint* outIntResult) {
    const auto* info = FindJniExportInfo(symbolName);
    if (info == nullptr || info->category != JniExportCategory::kOfflineBypass) {
        return false;
    }
    switch (info->bypassPolicy) {
        case BypassPolicy::kSkipCall:
            // Intentionally never resolve or invoke anti-cheat / Hercules symbols.
            break;
        case BypassPolicy::kIgnoreCallback:
            if (outBoolResult != nullptr) *outBoolResult = JNI_FALSE;
            if (outIntResult != nullptr) *outIntResult = 0;
            break;
        case BypassPolicy::kReturnFalse:
            if (outBoolResult != nullptr) *outBoolResult = JNI_FALSE;
            break;
        case BypassPolicy::kReturnZero:
            if (outIntResult != nullptr) *outIntResult = 0;
            break;
    }
    std::ostringstream oss;
    oss << "[SDK_BYPASS] module=" << info->moduleGroup
        << " policy=" << BypassPolicyToString(info->bypassPolicy)
        << " symbol=" << info->symbolName;
    runtime.EmitLog(JniLogLevel::kInfo, oss.str());
    return true;
}

} // namespace inotia4::bridge::jni_bridge
