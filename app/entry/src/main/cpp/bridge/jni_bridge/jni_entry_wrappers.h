#ifndef INOTIA4_BRIDGE_JNI_BRIDGE_JNI_ENTRY_WRAPPERS_H_
#define INOTIA4_BRIDGE_JNI_BRIDGE_JNI_ENTRY_WRAPPERS_H_

#include <cstddef>
#include <functional>
#include <string_view>
#include <unordered_map>

#include "bridge/jni_bridge/jni_inventory.h"
#include "bridge/jni_bridge/jni_runtime.h"
#include "bridge/jni_bridge/jni_types.h"

namespace inotia4::bridge::jni_bridge {

// Callback resolving a bare symbol name (e.g. from ElfLoader::FindSymbol or a mock table).
using SymbolLookupFn = std::function<void*(std::string_view symbolName)>;

// Typed C++ wrappers for the 31 core JNI exports of libgame.so plus offline bypass
// handling for the 34 third-party / anti-cheat SDK exports (docs/jni_interfaces.md).
class GameJniEntrypoints {
public:
    GameJniEntrypoints() = default;

    // Resolves the 31 core symbols via `lookup` (bypassing the 34 SDK symbols by design).
    // Returns the number of core symbols successfully resolved.
    size_t Bind(const SymbolLookupFn& lookup);

    size_t BoundCoreCount() const { return boundSymbols_.size(); }
    bool IsBound(std::string_view symbolName) const;

    // 1.1 Engine initialization & lifecycle (14)
    jint JniOnLoad(JniRuntime& runtime, void* reserved = nullptr) const;
    jint MainActivityNativeUseFmod(JniRuntime& runtime) const;
    void CWrapperNativeSetClass(JniRuntime& runtime) const;
    void CWrapperNativeInitialize(JniRuntime& runtime, std::string_view className) const;
    void CWrapperNativeFinalize(JniRuntime& runtime, std::string_view className) const;
    void CWrapperDataNativeInitialize(JniRuntime& runtime, jint tzRawOffsetMs) const;
    // Passes render width/height and safe-area/logical viewport parameters (6 ints in DEX sig).
    void CWrapperDataNativeSetScreenSize(
        JniRuntime& runtime,
        jint width,
        jint height,
        jint safeWidth,
        jint safeHeight,
        jint logicalWidth,
        jint logicalHeight) const;
    void CWrapperDataNativeFinalize(JniRuntime& runtime) const;
    void CCommonApiNativeInitialize(JniRuntime& runtime) const;
    void CCommonApiNativeUninitialize(JniRuntime& runtime) const;
    void CFontNativeFontInitialize(
        JniRuntime& runtime,
        jintArray pixelBuf,
        jint width,
        jint height,
        jint flag) const;
    void CEventHandlerNativeEventHandlerInitialize(
        JniRuntime& runtime,
        jobject metaBuf,
        jobject ringBuf,
        jint elemSize,
        jint capacity) const;
    void CEventHandlerNativeRemoveAll(JniRuntime& runtime) const;
    void CSensorNativeSensorInitialize(JniRuntime& runtime, jfloatArray values) const;

    // 1.2 Main loop & window events - CWrapperKernel (14)
    void CWrapperKernelNativeStart(JniRuntime& runtime) const;
    void CWrapperKernelNativeStartClet(JniRuntime& runtime) const;
    void CWrapperKernelNativeProcess(JniRuntime& runtime) const;
    void CWrapperKernelNativeCheckQueueEvent(JniRuntime& runtime) const;
    void CWrapperKernelNativeOnScreenSizeChanged(JniRuntime& runtime) const;
    void CWrapperKernelNativeReapplyScreenSize(JniRuntime& runtime, jint width, jint height) const;
    void CWrapperKernelNativeSetSafeInsets(
        JniRuntime& runtime,
        jint left,
        jint top,
        jint right,
        jint bottom) const;
    void CWrapperKernelNativeSurfaceRecreated(JniRuntime& runtime) const;
    void CWrapperKernelNativePause(JniRuntime& runtime) const;
    void CWrapperKernelNativePauseClet(JniRuntime& runtime) const;
    void CWrapperKernelNativeResume(JniRuntime& runtime) const;
    void CWrapperKernelNativeResumeClet(JniRuntime& runtime) const;
    void CWrapperKernelNativeDestroy(JniRuntime& runtime) const;
    void CWrapperKernelNativeDestroyClet(JniRuntime& runtime) const;

    // 1.3 Input & system callbacks (3)
    void WrapperUserDefinedNativeExitCB(JniRuntime& runtime) const;
    void CTextInputNativeCallback(JniRuntime& runtime, jint resultCode, jint inputFlags) const;
    void CUserInputNativeCallback(JniRuntime& runtime, jbyteArray data) const;

    // Offline SDK bypass dispatcher for all 34 non-game SDK / anti-cheat exports.
    // Applies the entry's BypassPolicy and returns true if `symbolName` is bypassed.
    static bool BypassSdkEntry(
        JniRuntime& runtime,
        std::string_view symbolName,
        jboolean* outBoolResult = nullptr,
        jint* outIntResult = nullptr);

private:
    void* LookupBound(JniRuntime& runtime, CoreJniSlot slot) const;
    void CallStaticVoid0(JniRuntime& runtime, CoreJniSlot slot, std::string_view className) const;
    void CallInstanceVoid0(JniRuntime& runtime, CoreJniSlot slot, std::string_view className) const;
    void CallInstanceVoidString(
        JniRuntime& runtime,
        CoreJniSlot slot,
        std::string_view className,
        std::string_view value) const;

    std::unordered_map<std::string_view, void*> boundSymbols_;
};

} // namespace inotia4::bridge::jni_bridge

#endif // INOTIA4_BRIDGE_JNI_BRIDGE_JNI_ENTRY_WRAPPERS_H_
