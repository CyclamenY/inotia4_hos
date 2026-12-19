#include "bridge/jni_bridge/jni_inventory.h"

#include <iterator>

namespace inotia4::bridge::jni_bridge {
namespace {

constexpr FindClassTargetInfo kFindClassTargets[] = {
    {"com/com2us/wrapper/kernel/CWrapperKernel", ClassHandlingStrategy::kCoreImplement},
    {"com/com2us/wrapper/function/CResource", ClassHandlingStrategy::kCoreImplement},
    {"com/com2us/wrapper/function/CFunction", ClassHandlingStrategy::kCoreImplement},
    {"com/com2us/wrapper/common/CCommonAPI", ClassHandlingStrategy::kCoreImplement},
    {"com/com2us/wrapper/WrapperStatistics", ClassHandlingStrategy::kStubNoop},
    {"com/com2us/wrapper/WrapperUserDefined", ClassHandlingStrategy::kOnDemand},
    {"com/com2us/peppermint/HubBridge", ClassHandlingStrategy::kOfflineBypass},
    {"com/com2us/module/manager/ModuleManager$SERVER_STATE", ClassHandlingStrategy::kOfflineBypass},
    {"java/io/FileDescriptor", ClassHandlingStrategy::kMinimalFake},
    {"java/lang/String", ClassHandlingStrategy::kMinimalFake},
};

constexpr JniExportEntryInfo kCoreJniEntries[] = {
    // 1.1 Engine init & lifecycle (14)
    {"JNI_OnLoad", "Lifecycle", "(JavaVM*, void*) -> jint", false, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_inotia4_normal_freefull_google_global_android_common_MainActivity_nativeUseFmod", "Lifecycle", "()I", false, JniExportCategory::kCore, BypassPolicy::kReturnZero},
    {"Java_com_com2us_wrapper_kernel_CWrapper_nativeSetClass", "Lifecycle", "()V", true, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CWrapper_nativeInitialize", "Lifecycle", "(Ljava/lang/String;)V", false, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CWrapper_nativeFinalize", "Lifecycle", "(Ljava/lang/String;)V", false, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CWrapperData_nativeInitialize", "Lifecycle", "(I)V", false, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CWrapperData_nativeSetScreenSize", "Lifecycle", "(IIIIII)V", false, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CWrapperData_nativeFinalize", "Lifecycle", "()V", false, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_common_CCommonAPI_nativeInitialize", "Lifecycle", "()V", true, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_common_CCommonAPI_nativeUninitialize", "Lifecycle", "()V", true, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_font_CFont_nativeFontInitialize", "Lifecycle", "([IIII)V", false, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CEventHandler_nativeEventHandlerInitialize", "Lifecycle", "(Ljava/nio/ByteBuffer;Ljava/nio/ByteBuffer;II)V", false, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CEventHandler_nativeRemoveAll", "Lifecycle", "()V", false, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_sensor_CSensor_nativeSensorInitialize", "Lifecycle", "([F)V", false, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},

    // 1.2 Main loop & window events - CWrapperKernel (14)
    {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeStart", "CWrapperKernel", "()V", true, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeStartClet", "CWrapperKernel", "()V", true, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeProcess", "CWrapperKernel", "()V", true, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeCheckQueueEvent", "CWrapperKernel", "()V", true, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeOnScreenSizeChanged", "CWrapperKernel", "()V", true, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeReapplyScreenSize", "CWrapperKernel", "(II)V", true, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeSetSafeInsets", "CWrapperKernel", "(IIII)V", true, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeSurfaceRecreated", "CWrapperKernel", "()V", true, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativePause", "CWrapperKernel", "()V", true, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativePauseClet", "CWrapperKernel", "()V", true, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeResume", "CWrapperKernel", "()V", true, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeResumeClet", "CWrapperKernel", "()V", true, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeDestroy", "CWrapperKernel", "()V", true, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeDestroyClet", "CWrapperKernel", "()V", true, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},

    // 1.3 Input & system callbacks (3)
    {"Java_com_com2us_wrapper_WrapperUserDefined_nativeExitCB", "InputAndSystem", "()V", true, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_ui_CTextInput_nativeCallback", "InputAndSystem", "(II)V", false, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_ui_CUserInput_nativeCallback", "InputAndSystem", "([B)V", false, JniExportCategory::kCore, BypassPolicy::kIgnoreCallback},
};

constexpr JniExportEntryInfo kSdkBypassEntries[] = {
    // ActiveUser (12)
    {"Java_com_com2us_module_activeuser_ActiveUser_jniInitialize", "ActiveUser", "(Lcom/com2us/module/activeuser/useragree/UserAgreeManager;)V", false, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_activeuser_ActiveUser_jniUninitialize", "ActiveUser", "()V", false, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_activeuser_ActiveUser_jniActiveUserNotifier", "ActiveUser", "(JI)V", false, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_activeuser_ActiveUser_jniUserAgreeNotifier", "ActiveUser", "(JI)V", false, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_activeuser_ActiveUser_jniNoticePopupNotifier", "ActiveUser", "(JILjava/lang/String;)V", false, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_activeuser_ActiveUser_jniNoticeShowPopupNotifier", "ActiveUser", "(JI)V", false, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_activeuser_ActiveUser_jniGetAgeRangeNotifier", "ActiveUser", "(JIIIILjava/lang/String;Ljava/lang/String;)V", false, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_activeuser_ActiveUser_jniGetAgeRangeExNotifier", "ActiveUser", "(JIIIILjava/lang/String;Ljava/lang/String;I)V", false, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_activeuser_ActiveUser_jniShowAgeRangeUpdatePermissionNotifier", "ActiveUser", "(JIIIILjava/lang/String;Ljava/lang/String;)V", false, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_activeuser_ActiveUser_jniShowAgeRangeUpdatePermissionExNotifier", "ActiveUser", "(JIIIILjava/lang/String;Ljava/lang/String;I)V", false, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_activeuser_ActiveUser_jniPermissionViewDataNotifier", "ActiveUser", "(JLjava/lang/String;)V", false, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_activeuser_ActiveUser_jniRequestUserPermissionsNotifier", "ActiveUser", "(JILjava/lang/String;Ljava/lang/String;)V", false, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},

    // InAppV4 (10)
    {"Java_com_com2us_module_inappv4_InAppV4_jniInAppV4Initialize", "InAppV4", "(Lcom/com2us/module/inappv4/InAppV4;)V", true, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_inappv4_InAppV4_csPurchaseCB", "InAppV4", "(JIILjava/lang/String;Ljava/lang/Object;)V", true, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_inappv4_InAppV4_csRestoreCB", "InAppV4", "(JIILjava/lang/String;Ljava/lang/Object;)V", true, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_inappv4_InAppV4_csGetProductInfoCB", "InAppV4", "(JIILjava/lang/String;Ljava/lang/Object;)V", true, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_inappv4_InAppV4_csGetBalanceInfoCB", "InAppV4", "(JIILjava/lang/String;I)V", true, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_inappv4_InAppV4_csMarketListCB", "InAppV4", "(JIILjava/lang/String;Ljava/lang/Object;)V", true, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_inappv4_InAppV4_csCheckPromotePurchaseCB", "InAppV4", "(JIILjava/lang/String;Ljava/lang/String;)V", true, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_inappv4_InAppV4_csIapV4LifecycleCB", "InAppV4", "(JILjava/lang/String;)V", true, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_inappv4_InAppV4_csIapV4ShowInAppMessagesCB", "InAppV4", "(JI)V", true, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_inappv4_InAppV4_csTransactionFinishCB", "InAppV4", "(JIILjava/lang/String;Ljava/lang/String;)V", true, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},

    // Mercury (5)
    {"Java_com_com2us_module_mercury_Mercury_nativeMercuryInitialize", "Mercury", "()V", false, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_mercury_Mercury_nativeMercuryCallBack", "Mercury", "(J)V", false, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_mercury_Mercury_nativeMercuryCallBackWithData", "Mercury", "(ILjava/lang/String;)V", false, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_mercury_Mercury_jniRequestGetBannerInfoNotifier", "Mercury", "(JILjava/lang/String;)V", false, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_module_mercury_Mercury_jniRequestUAInfoNotifier", "Mercury", "(JILjava/lang/String;)V", false, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},

    // HubBridge (2)
    {"Java_com_com2us_peppermint_HubBridge_callCSHubInitialize", "HubBridge", "()V", true, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_peppermint_HubBridge_hubCallbackWithJSON", "HubBridge", "(Ljava/lang/String;JJ)V", true, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},

    // CWrapperHttp (3)
    {"Java_com_com2us_wrapper_network_CWrapperHttp_nativeConnectCB", "CWrapperHttp", "(II)V", true, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_network_CWrapperHttp_nativeConnectingCB", "CWrapperHttp", "(I[BII)V", true, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},
    {"Java_com_com2us_wrapper_network_CWrapperHttp_nativeIsExistConnectingCB", "CWrapperHttp", "(I)Z", true, JniExportCategory::kOfflineBypass, BypassPolicy::kReturnFalse},

    // CUtility (1)
    {"Java_com_com2us_wrapper_utility_CUtility_nativeWebviewCB", "CUtility", "(I)V", true, JniExportCategory::kOfflineBypass, BypassPolicy::kIgnoreCallback},

    // Hercules anti-cheat (1)
    {"Java_com_com2us_inotia4_normal_freefull_google_global_android_common_MainActivity_nativeHerculesInit", "Hercules", "()V", false, JniExportCategory::kOfflineBypass, BypassPolicy::kSkipCall},
};

static_assert(std::size(kFindClassTargets) == kFindClassTargetCount, "FindClass target count must be 10");
static_assert(std::size(kCoreJniEntries) == kCoreJniEntryCount, "Core JNI entry count must be 31");
static_assert(std::size(kSdkBypassEntries) == kSdkBypassEntryCount, "SDK bypass entry count must be 34");
static_assert(std::size(kCoreJniEntries) + std::size(kSdkBypassEntries) == kTotalLibgameJniExports,
              "Total libgame JNI exports must be 65");

} // namespace

const FindClassTargetInfo* GetFindClassTargets(size_t* outCount) {
    if (outCount != nullptr) {
        *outCount = std::size(kFindClassTargets);
    }
    return kFindClassTargets;
}

const FindClassTargetInfo* FindClassTargetByName(std::string_view className) {
    for (const auto& target : kFindClassTargets) {
        if (className == target.className) {
            return &target;
        }
    }
    return nullptr;
}

const JniExportEntryInfo* GetCoreJniEntries(size_t* outCount) {
    if (outCount != nullptr) {
        *outCount = std::size(kCoreJniEntries);
    }
    return kCoreJniEntries;
}

const char* GetCoreJniSymbolName(CoreJniSlot slot) {
    const auto idx = static_cast<size_t>(slot);
    return idx < std::size(kCoreJniEntries) ? kCoreJniEntries[idx].symbolName : "";
}

const char* BypassPolicyToString(BypassPolicy policy) {
    switch (policy) {
        case BypassPolicy::kSkipCall: return "skip_call";
        case BypassPolicy::kIgnoreCallback: return "ignore_callback";
        case BypassPolicy::kReturnFalse: return "return_false";
        case BypassPolicy::kReturnZero: return "return_zero";
        default: return "unknown";
    }
}

const JniExportEntryInfo* GetSdkBypassEntries(size_t* outCount) {
    if (outCount != nullptr) {
        *outCount = std::size(kSdkBypassEntries);
    }
    return kSdkBypassEntries;
}

const JniExportEntryInfo* FindJniExportInfo(std::string_view symbolName) {
    for (const auto& entry : kCoreJniEntries) {
        if (symbolName == entry.symbolName) {
            return &entry;
        }
    }
    for (const auto& entry : kSdkBypassEntries) {
        if (symbolName == entry.symbolName) {
            return &entry;
        }
    }
    return nullptr;
}

JniExportCategory ClassifyJniExport(std::string_view symbolName) {
    const auto* info = FindJniExportInfo(symbolName);
    return info != nullptr ? info->category : JniExportCategory::kUnknown;
}

bool IsOfflineBypassedSymbol(std::string_view symbolName) {
    return ClassifyJniExport(symbolName) == JniExportCategory::kOfflineBypass;
}

} // namespace inotia4::bridge::jni_bridge
