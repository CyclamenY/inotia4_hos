#ifndef INOTIA4_BRIDGE_JNI_BRIDGE_JNI_INVENTORY_H_
#define INOTIA4_BRIDGE_JNI_BRIDGE_JNI_INVENTORY_H_

#include <cstddef>
#include <string_view>

namespace inotia4::bridge::jni_bridge {

enum class ClassHandlingStrategy {
    kCoreImplement,   // CWrapperKernel, CResource, CFunction, CCommonAPI
    kMinimalFake,     // java/io/FileDescriptor, java/lang/String
    kStubNoop,        // WrapperStatistics
    kOfflineBypass,   // HubBridge, ModuleManager$SERVER_STATE
    kOnDemand,        // WrapperUserDefined
};

struct FindClassTargetInfo {
    const char* className;
    ClassHandlingStrategy strategy;
};

enum class JniExportCategory {
    kUnknown = 0,
    kCore,
    kOfflineBypass,
};

enum class BypassPolicy {
    kSkipCall = 0,        // Never invoke (e.g. MainActivity.nativeHerculesInit)
    kIgnoreCallback,      // Safe no-op / offline drop
    kReturnFalse,         // Offline query returns false
    kReturnZero,          // Offline query returns 0
};

struct JniExportEntryInfo {
    const char* symbolName;
    const char* moduleGroup;
    const char* dexSignature;
    bool isStatic;
    JniExportCategory category;
    BypassPolicy bypassPolicy;
};

constexpr size_t kFindClassTargetCount = 10;
constexpr size_t kCoreJniEntryCount = 31;
constexpr size_t kSdkBypassEntryCount = 34;
constexpr size_t kTotalLibgameJniExports = 65;

// Stable indices into GetCoreJniEntries() so wrappers share one symbol-name source of truth.
enum class CoreJniSlot : size_t {
    kJniOnLoad = 0,
    kMainActivityUseFmod,
    kCWrapperSetClass,
    kCWrapperInitialize,
    kCWrapperFinalize,
    kCWrapperDataInitialize,
    kCWrapperDataSetScreenSize,
    kCWrapperDataFinalize,
    kCCommonApiInitialize,
    kCCommonApiUninitialize,
    kCFontInitialize,
    kCEventHandlerInitialize,
    kCEventHandlerRemoveAll,
    kCSensorInitialize,
    kKernelStart,
    kKernelStartClet,
    kKernelProcess,
    kKernelCheckQueueEvent,
    kKernelOnScreenSizeChanged,
    kKernelReapplyScreenSize,
    kKernelSetSafeInsets,
    kKernelSurfaceRecreated,
    kKernelPause,
    kKernelPauseClet,
    kKernelResume,
    kKernelResumeClet,
    kKernelDestroy,
    kKernelDestroyClet,
    kWrapperUserDefinedExitCB,
    kCTextInputCallback,
    kCUserInputCallback,
};

const char* GetCoreJniSymbolName(CoreJniSlot slot);
const char* BypassPolicyToString(BypassPolicy policy);

// Returns the 10 FindClass targets extracted from libgame.so (docs/jni_interfaces.md §3).
const FindClassTargetInfo* GetFindClassTargets(size_t* outCount);
const FindClassTargetInfo* FindClassTargetByName(std::string_view className);

// Returns the 31 core JNI exports (JNI_OnLoad + 30 Java_* entrypoints).
const JniExportEntryInfo* GetCoreJniEntries(size_t* outCount);

// Returns the 34 third-party / anti-cheat SDK exports covered by offline bypass.
const JniExportEntryInfo* GetSdkBypassEntries(size_t* outCount);

// Classifies any libgame.so JNI export symbol name.
const JniExportEntryInfo* FindJniExportInfo(std::string_view symbolName);
JniExportCategory ClassifyJniExport(std::string_view symbolName);
bool IsOfflineBypassedSymbol(std::string_view symbolName);

} // namespace inotia4::bridge::jni_bridge

#endif // INOTIA4_BRIDGE_JNI_BRIDGE_JNI_INVENTORY_H_
