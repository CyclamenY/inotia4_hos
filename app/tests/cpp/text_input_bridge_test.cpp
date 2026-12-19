#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "bridge/audio/audio_stub.h"
#include "bridge/jni_bridge/cresource_hooks.h"
#include "bridge/jni_bridge/jni_entry_wrappers.h"
#include "bridge/jni_bridge/jni_runtime.h"
#include "bridge/jni_bridge/platform_hooks.h"
#include "bridge/jni_bridge/text_input_hooks.h"
#include "runtime/game_controller.h"

namespace {

using inotia4::bridge::audio::SilentAudioBackend;
using inotia4::bridge::jni_bridge::GameJniEntrypoints;
using inotia4::bridge::jni_bridge::JNI_FALSE;
using inotia4::bridge::jni_bridge::JNI_TRUE;
using inotia4::bridge::jni_bridge::JNIEnv;
using inotia4::bridge::jni_bridge::JniLogLevel;
using inotia4::bridge::jni_bridge::JniRuntime;
using inotia4::bridge::jni_bridge::PlatformJniCallbacks;
using inotia4::bridge::jni_bridge::RegisterPlatformJniHooks;
using inotia4::bridge::jni_bridge::RegisterSandboxJniHooks;
using inotia4::bridge::jni_bridge::RegisterTextInputHooks;
using inotia4::bridge::jni_bridge::SandboxResourceConfig;
using inotia4::bridge::jni_bridge::SandboxResourceRegistry;
using inotia4::bridge::jni_bridge::TextInputBridge;
using inotia4::bridge::jni_bridge::TextInputKind;
using inotia4::bridge::jni_bridge::jbyte;
using inotia4::bridge::jni_bridge::jbyteArray;
using inotia4::bridge::jni_bridge::jclass;
using inotia4::bridge::jni_bridge::jint;
using inotia4::bridge::jni_bridge::jintArray;
using inotia4::bridge::jni_bridge::jlong;
using inotia4::bridge::jni_bridge::jmethodID;
using inotia4::bridge::jni_bridge::jobject;
using inotia4::bridge::jni_bridge::jsize;
using inotia4::bridge::jni_bridge::jstring;
using inotia4::runtime::GameController;
using inotia4::runtime::GameControllerConfig;

struct CapturedCallbacks {
    int userInputCalls = 0;
    bool userInputByteArrayWasNull = false;
    std::string lastUserInputUtf8;
    int textInputCalls = 0;
    jint lastTextInputId = -1;
    jint lastTextInputEvent = -1;
    int exitCbCalls = 0;
};

CapturedCallbacks* g_captured = nullptr;

extern "C" void FakeUserInputNativeCallback(JNIEnv* env, jobject, jbyteArray data) {
    if (g_captured == nullptr) {
        return;
    }
    ++g_captured->userInputCalls;
    if (data == nullptr) {
        g_captured->userInputByteArrayWasNull = true;
        return;
    }
    const jsize len = env->functions->GetArrayLength(env, data);
    g_captured->lastUserInputUtf8.assign(static_cast<size_t>(len), '\0');
    if (len > 0) {
        env->functions->GetByteArrayRegion(
            env,
            data,
            0,
            len,
            reinterpret_cast<jbyte*>(g_captured->lastUserInputUtf8.data()));
    }
}

extern "C" void FakeTextInputNativeCallback(JNIEnv*, jobject, jint id, jint eventCode) {
    if (g_captured == nullptr) {
        return;
    }
    ++g_captured->textInputCalls;
    g_captured->lastTextInputId = id;
    g_captured->lastTextInputEvent = eventCode;
}

extern "C" void FakeWrapperUserDefinedNativeExitCB(JNIEnv*, jobject) {
    if (g_captured == nullptr) {
        return;
    }
    ++g_captured->exitCbCalls;
}

extern "C" void NoOpVoid(JNIEnv*, jobject) {}
extern "C" int FakeJniOnLoad(void*, void*) { return 0x00010006; }
extern "C" void NoOpInt2(JNIEnv*, jobject, jint, jint) {}
extern "C" void NoOpSetClass(JNIEnv*, jclass, jobject) {}
extern "C" void NoOpBufInit(JNIEnv*, jobject, jobject, jint) {}
extern "C" void NoOpSetData(JNIEnv*, jobject, jobject, jint, jint, jint, jint, jint, jint, jint, jint, jint, jint, jint) {}

void* LookupFakeGameSymbols(std::string_view name) {
    if (name == "JNI_OnLoad") {
        return reinterpret_cast<void*>(FakeJniOnLoad);
    }
    if (name == "Java_com_com2us_wrapper_ui_CUserInput_nativeCallback") {
        return reinterpret_cast<void*>(FakeUserInputNativeCallback);
    }
    if (name == "Java_com_com2us_wrapper_ui_CTextInput_nativeCallback") {
        return reinterpret_cast<void*>(FakeTextInputNativeCallback);
    }
    if (name == "Java_com_com2us_wrapper_WrapperUserDefined_nativeExitCB") {
        return reinterpret_cast<void*>(FakeWrapperUserDefinedNativeExitCB);
    }
    if (name == "Java_com_com2us_wrapper_kernel_CWrapper_nativeSetClass") {
        return reinterpret_cast<void*>(NoOpSetClass);
    }
    if (name == "Java_com_com2us_wrapper_kernel_CWrapper_nativeInitialize" ||
        name == "Java_com_com2us_wrapper_kernel_CWrapper_nativeFinalize" ||
        name == "Java_com_com2us_wrapper_kernel_CWrapperData_nativeInitialize" ||
        name == "Java_com_com2us_wrapper_kernel_CWrapperData_nativeFinalize" ||
        name == "Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeStart" ||
        name == "Java_com_com2us_wrapper_kernel_CWrapperKernel_nativePause" ||
        name == "Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeResume" ||
        name == "Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeDestroy" ||
        name == "Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeProcess" ||
        name == "Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeStartClet" ||
        name == "Java_com_com2us_wrapper_kernel_CWrapperKernel_nativePauseClet" ||
        name == "Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeResumeClet" ||
        name == "Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeDestroyClet" ||
        name == "Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeReapplyScreenSize" ||
        name == "Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeSurfaceRecreated" ||
        name == "Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeCheckQueueEvent" ||
        name == "Java_com_com2us_wrapper_font_CFont_nativeFontInitialize") {
        return reinterpret_cast<void*>(NoOpVoid);
    }
    if (name == "Java_com_com2us_wrapper_kernel_CWrapperData_nativeSetScreenSize" ||
        name == "Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeOnScreenSizeChanged") {
        return reinterpret_cast<void*>(NoOpInt2);
    }
    if (name == "Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeSetSafeInsets") {
        return reinterpret_cast<void*>(NoOpSetData);
    }
    if (name == "Java_com_com2us_wrapper_kernel_CEventHandler_nativeEventHandlerInitialize") {
        return reinterpret_cast<void*>(NoOpBufInit);
    }
    return nullptr;
}

void AttachWarningCollector(JniRuntime& runtime, std::vector<std::string>* outWarnings) {
    runtime.SetLogCallback([outWarnings](JniLogLevel level, std::string_view msg) {
        if (level >= JniLogLevel::kWarn && outWarnings != nullptr) {
            outWarnings->emplace_back(msg);
        }
    });
}

jbyteArray MakeJniByteArray(JNIEnv* env, std::string_view utf8) {
    jbyteArray arr = env->functions->NewByteArray(env, static_cast<jsize>(utf8.size()));
    if (arr != nullptr && !utf8.empty()) {
        env->functions->SetByteArrayRegion(
            env,
            arr,
            0,
            static_cast<jsize>(utf8.size()),
            reinterpret_cast<const jbyte*>(utf8.data()));
    }
    return arr;
}

TEST(TextInputBridgeTest, Utf8CountAndTruncationNeverSplitsMultibyteCjk) {
    const std::string name = u8"黑暗骑士A1";
    EXPECT_EQ(TextInputBridge::Utf8CodePointCount(name), 6);
    EXPECT_EQ(TextInputBridge::TruncateUtf8CodePoints(name, 4), std::string(u8"黑暗骑士"));
    EXPECT_EQ(TextInputBridge::TruncateUtf8CodePoints(name, 5), std::string(u8"黑暗骑士A"));
    EXPECT_EQ(TextInputBridge::TruncateUtf8CodePoints(name, 0), name);
}

TEST(TextInputBridgeTest, UserInputJniConfirmAndCancelAlwaysEmitNonNullByteArray) {
    JniRuntime runtime;
    std::vector<std::string> warnings;
    AttachWarningCollector(runtime, &warnings);

    int wakeups = 0;
    auto bridge = std::make_shared<TextInputBridge>([&]() { ++wakeups; });
    RegisterTextInputHooks(runtime, bridge);

    JNIEnv* env = runtime.Env();
    jclass cls = env->functions->FindClass(env, "com/com2us/wrapper/ui/CUserInput");
    ASSERT_NE(cls, nullptr);
    jobject obj = runtime.CreateInstance("com/com2us/wrapper/ui/CUserInput");
    jmethodID midOpen = env->functions->GetMethodID(env, cls, "createUserInput", "(I)V");
    jmethodID midOpenEx = env->functions->GetMethodID(env, cls, "createUserInput", "(I[B)V");
    jmethodID midDestroy = env->functions->GetMethodID(env, cls, "destroyUserInput", "()V");
    ASSERT_NE(midOpen, nullptr);
    ASSERT_NE(midOpenEx, nullptr);
    ASSERT_NE(midDestroy, nullptr);

    // 1. Open via createUserInput(I) and cancel -> must deliver empty non-null byte array
    env->functions->CallVoidMethod(env, obj, midOpen, 3);
    auto snap1 = bridge->CurrentRequest();
    ASSERT_TRUE(snap1.active);
    EXPECT_EQ(snap1.kind, TextInputKind::kUserInput);
    EXPECT_EQ(snap1.inputType, 3);
    EXPECT_EQ(snap1.initialText, "");
    EXPECT_EQ(wakeups, 1);

    EXPECT_FALSE(bridge->SubmitResult(snap1.requestId + 99, true, "stale"));
    EXPECT_TRUE(bridge->SubmitResult(snap1.requestId, false, u8"忽略文本"));
    EXPECT_FALSE(bridge->CurrentRequest().active);

    CapturedCallbacks cap;
    g_captured = &cap;
    GameJniEntrypoints entrypoints;
    entrypoints.Bind([](std::string_view n) -> void* { return LookupFakeGameSymbols(n); });
    EXPECT_EQ(bridge->DrainPendingCallbacks(runtime, entrypoints), 1u);
    EXPECT_EQ(cap.userInputCalls, 1);
    EXPECT_FALSE(cap.userInputByteArrayWasNull);
    EXPECT_EQ(cap.lastUserInputUtf8, "");

    // 2. Open via createUserInput(I[B) and confirm CJK text
    const std::string init = u8"基恩";
    jbyteArray initArr = MakeJniByteArray(env, init);
    env->functions->CallVoidMethod(env, obj, midOpenEx, 1, initArr);

    auto snap2 = bridge->CurrentRequest();
    ASSERT_TRUE(snap2.active);
    EXPECT_EQ(snap2.initialText, init);
    const std::string chosen = u8"暗影骑士";
    EXPECT_TRUE(bridge->SubmitResult(snap2.requestId, true, chosen));
    EXPECT_EQ(bridge->DrainPendingCallbacks(runtime, entrypoints), 1u);
    EXPECT_EQ(cap.userInputCalls, 2);
    EXPECT_FALSE(cap.userInputByteArrayWasNull);
    EXPECT_EQ(cap.lastUserInputUtf8, chosen);

    // 3. Open then destroyUserInput() clears active prompt
    env->functions->CallVoidMethod(env, obj, midOpen, 2);
    ASSERT_TRUE(bridge->CurrentRequest().active);
    env->functions->CallVoidMethod(env, obj, midDestroy);
    EXPECT_FALSE(bridge->CurrentRequest().active);
    EXPECT_TRUE(warnings.empty());
    g_captured = nullptr;
}

TEST(TextInputBridgeTest, CTextInputPropertiesAndLiveSnapshotSyncZeroUnimpl) {
    JniRuntime runtime;
    std::vector<std::string> warnings;
    AttachWarningCollector(runtime, &warnings);

    auto bridge = std::make_shared<TextInputBridge>();
    RegisterTextInputHooks(runtime, bridge);

    JNIEnv* env = runtime.Env();
    jclass cls = env->functions->FindClass(env, "com/com2us/wrapper/ui/CTextInput");
    ASSERT_NE(cls, nullptr);
    jobject obj = runtime.CreateInstance("com/com2us/wrapper/ui/CTextInput");

    jmethodID midCreate = env->functions->GetMethodID(env, cls, "create", "(IIIII)I");
    jmethodID midSetMaxLen = env->functions->GetMethodID(env, cls, "setPropertyMaxTextLength", "(II)Z");
    jmethodID midSetText = env->functions->GetMethodID(env, cls, "setPropertyText", "(I[B)Z");
    jmethodID midGetText = env->functions->GetMethodID(env, cls, "getPropertyText", "(I)[B");
    jmethodID midGetLen = env->functions->GetMethodID(env, cls, "getPropertyTextLength", "(I)I");
    jmethodID midGetBytes = env->functions->GetMethodID(env, cls, "getPropertyTextBytes", "(I)I");
    jmethodID midSetFrame = env->functions->GetMethodID(env, cls, "setPropertyFrame", "(I[I)Z");
    jmethodID midGetFrame = env->functions->GetMethodID(env, cls, "getPropertyFrame", "(I)[I");
    jmethodID midSetFocus = env->functions->GetMethodID(env, cls, "setPropertyFocus", "(IZ)Z");
    jmethodID midGetFocus = env->functions->GetMethodID(env, cls, "getPropertyFocus", "(I)I");
    jmethodID midSetSecure = env->functions->GetMethodID(env, cls, "setPropertySecure", "(IZ)Z");
    jmethodID midGetSecure = env->functions->GetMethodID(env, cls, "getPropertySecure", "(I)I");
    jmethodID midSetHolder = env->functions->GetMethodID(env, cls, "setPropertyPlaceHolder", "(I[B)Z");
    jmethodID midForceReturn = env->functions->GetMethodID(env, cls, "requestReturnEventForcedly", "(I)I");
    jmethodID midDestroy = env->functions->GetMethodID(env, cls, "destroy", "(I)Z");

    const jint id = env->functions->CallIntMethod(env, obj, midCreate, 10, 20, 200, 40, 1);
    ASSERT_GT(id, 0);

    EXPECT_EQ(env->functions->CallBooleanMethod(env, obj, midSetMaxLen, id, 4), JNI_TRUE);
    jbyteArray txtArr = MakeJniByteArray(env, u8"黑暗骑士王");
    EXPECT_EQ(env->functions->CallBooleanMethod(env, obj, midSetText, id, txtArr), JNI_TRUE);
    EXPECT_EQ(env->functions->CallIntMethod(env, obj, midGetLen, id), 4);
    EXPECT_EQ(env->functions->CallIntMethod(env, obj, midGetBytes, id), 12);

    jbyteArray gotTxt = reinterpret_cast<jbyteArray>(
        env->functions->CallObjectMethod(env, obj, midGetText, id));
    ASSERT_NE(gotTxt, nullptr);
    ASSERT_EQ(env->functions->GetArrayLength(env, gotTxt), 12);

    jintArray frameArr = env->functions->NewIntArray(env, 4);
    jint newFrame[4]{1, 2, 300, 50};
    env->functions->SetIntArrayRegion(env, frameArr, 0, 4, newFrame);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, obj, midSetFrame, id, frameArr), JNI_TRUE);
    jintArray gotFrame = reinterpret_cast<jintArray>(
        env->functions->CallObjectMethod(env, obj, midGetFrame, id));
    ASSERT_NE(gotFrame, nullptr);
    jint frameOut[4]{};
    env->functions->GetIntArrayRegion(env, gotFrame, 0, 4, frameOut);
    EXPECT_EQ(frameOut[2], 300);

    EXPECT_EQ(env->functions->CallBooleanMethod(env, obj, midSetSecure, id, JNI_TRUE), JNI_TRUE);
    EXPECT_EQ(env->functions->CallIntMethod(env, obj, midGetSecure, id), 1);

    EXPECT_EQ(env->functions->CallBooleanMethod(env, obj, midSetFocus, id, JNI_TRUE), JNI_TRUE);
    EXPECT_EQ(env->functions->CallIntMethod(env, obj, midGetFocus, id), 1);

    auto snap1 = bridge->CurrentRequest();
    ASSERT_TRUE(snap1.active);
    EXPECT_EQ(snap1.kind, TextInputKind::kTextInput);
    EXPECT_EQ(snap1.textInputId, id);
    EXPECT_EQ(snap1.maxLength, 4);
    EXPECT_TRUE(snap1.secure);

    // Mutating placeholder while focused must bump requestId for UI refresh.
    jbyteArray holderArr = MakeJniByteArray(env, u8"新角色名");
    EXPECT_EQ(env->functions->CallBooleanMethod(env, obj, midSetHolder, id, holderArr), JNI_TRUE);
    auto snap2 = bridge->CurrentRequest();
    EXPECT_GT(snap2.requestId, snap1.requestId);
    EXPECT_EQ(snap2.placeholder, std::string(u8"新角色名"));

    EXPECT_TRUE(bridge->SubmitResult(snap2.requestId, true, u8"圣骑士99"));
    EXPECT_EQ(env->functions->CallIntMethod(env, obj, midGetFocus, id), 0);
    EXPECT_EQ(env->functions->CallIntMethod(env, obj, midGetLen, id), 4);

    CapturedCallbacks cap;
    g_captured = &cap;
    GameJniEntrypoints entrypoints;
    entrypoints.Bind([](std::string_view n) -> void* { return LookupFakeGameSymbols(n); });
    EXPECT_EQ(bridge->DrainPendingCallbacks(runtime, entrypoints), 1u);
    EXPECT_EQ(cap.textInputCalls, 1);
    EXPECT_EQ(cap.lastTextInputId, id);
    EXPECT_EQ(cap.lastTextInputEvent, 0);

    EXPECT_EQ(env->functions->CallIntMethod(env, obj, midForceReturn, id), 1);
    EXPECT_EQ(bridge->DrainPendingCallbacks(runtime, entrypoints), 1u);
    EXPECT_EQ(cap.textInputCalls, 2);

    EXPECT_EQ(env->functions->CallBooleanMethod(env, obj, midDestroy, id), JNI_TRUE);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, obj, midDestroy, id), JNI_FALSE);
    EXPECT_TRUE(warnings.empty());
    g_captured = nullptr;
}

TEST(TextInputBridgeTest, GameControllerDrainsCallbackAndResetsOnReboot) {
    JniRuntime runtime;
    SilentAudioBackend audio;
    GameController controller;

    // TextInput() is already initialized prior to Boot() so NAPI polling never races.
    ASSERT_NE(controller.TextInput(), nullptr);

    GameControllerConfig cfg;
    cfg.filesDir = "/data/storage/el2/base/haps/entry/files";
    cfg.packageName = "com.cyclameny.inotia4";
    cfg.width = 1080;
    cfg.height = 600;

    std::string bootErr;
    ASSERT_TRUE(controller.Boot(
        cfg,
        runtime,
        audio,
        [](std::string_view n) -> void* { return LookupFakeGameSymbols(n); },
        [](std::string*) { return true; },
        {},
        &bootErr))
        << bootErr;

    JNIEnv* env = runtime.Env();
    jclass cls = env->functions->FindClass(env, "com/com2us/wrapper/ui/CUserInput");
    jobject obj = runtime.CreateInstance("com/com2us/wrapper/ui/CUserInput");
    jmethodID midOpen = env->functions->GetMethodID(env, cls, "createUserInput", "(I)V");
    env->functions->CallVoidMethod(env, obj, midOpen, 0);

    const auto snap = controller.TextInput()->CurrentRequest();
    ASSERT_TRUE(snap.active);
    EXPECT_TRUE(controller.TextInput()->SubmitResult(snap.requestId, true, u8"测试勇者"));
    EXPECT_TRUE(controller.ConsumeRenderRequested());

    CapturedCallbacks cap;
    g_captured = &cap;
    ASSERT_TRUE(controller.TickFrame());
    EXPECT_EQ(cap.userInputCalls, 1);
    EXPECT_EQ(cap.lastUserInputUtf8, std::string(u8"测试勇者"));
    g_captured = nullptr;

    // Queue an unresolved prompt and reboot; Reset() must clear stale state.
    env->functions->CallVoidMethod(env, obj, midOpen, 0);
    ASSERT_TRUE(controller.TextInput()->CurrentRequest().active);
    ASSERT_TRUE(controller.Boot(
        cfg,
        runtime,
        audio,
        [](std::string_view n) -> void* { return LookupFakeGameSymbols(n); },
        [](std::string*) { return true; },
        {},
        &bootErr))
        << bootErr;
    EXPECT_FALSE(controller.TextInput()->CurrentRequest().active);
    EXPECT_EQ(controller.TextInput()->PendingCallbackCount(), 0u);
}

TEST(TextInputBridgeTest, JsonSnapshotEscapesSpecialCharactersAndUtf8) {
    inotia4::bridge::jni_bridge::TextInputRequestSnapshot snap;
    snap.active = true;
    snap.requestId = 42;
    snap.kind = TextInputKind::kUserInput;
    snap.textInputId = 0;
    snap.inputType = 1;
    snap.maxLength = 12;
    snap.secure = false;
    snap.initialText = u8"黑暗\"骑士\n";
    snap.placeholder = u8"请输入角色名\\hero";

    const std::string json = TextInputBridge::FormatRequestSnapshotJson(snap);
    EXPECT_NE(json.find("\"requestId\":42"), std::string::npos);
    EXPECT_NE(json.find("\"initialText\":\"黑暗\\\"骑士\\n\""), std::string::npos);
    EXPECT_NE(json.find("\"placeholder\":\"请输入角色名\\\\hero\""), std::string::npos);
}

TEST(PlatformHooksTest, WrapperUserDefinedAchievementStubsProduceZeroUnimpl) {
    JniRuntime runtime;
    std::vector<std::string> warnings;
    AttachWarningCollector(runtime, &warnings);

    RegisterPlatformJniHooks(runtime, PlatformJniCallbacks{});

    JNIEnv* env = runtime.Env();
    jclass cls = env->functions->FindClass(env, "com/com2us/wrapper/WrapperUserDefined");
    ASSERT_NE(cls, nullptr);

    auto achId = env->functions->NewStringUTF(env, "CgkI18jg34wPEAIQGA");
    jmethodID midUnlock =
        env->functions->GetStaticMethodID(env, cls, "UnlockAchievement", "(Ljava/lang/String;)V");
    jmethodID midInc =
        env->functions->GetStaticMethodID(env, cls, "IncrementAchievement", "(Ljava/lang/String;I)V");
    jmethodID midShowAch =
        env->functions->GetStaticMethodID(env, cls, "ShowAchievements", "()V");
    jmethodID midSubmit =
        env->functions->GetStaticMethodID(env, cls, "SubmitLeaderboardScore", "(Ljava/lang/String;J)V");
    jmethodID midShowLb =
        env->functions->GetStaticMethodID(env, cls, "ShowLeaderboard", "(Ljava/lang/String;)V");
    jmethodID midShowAllLb =
        env->functions->GetStaticMethodID(env, cls, "ShowAllLeaderboards", "()V");

    ASSERT_NE(midUnlock, nullptr);
    ASSERT_NE(midInc, nullptr);
    ASSERT_NE(midShowAch, nullptr);
    ASSERT_NE(midSubmit, nullptr);
    ASSERT_NE(midShowLb, nullptr);
    ASSERT_NE(midShowAllLb, nullptr);

    env->functions->CallStaticVoidMethod(env, cls, midUnlock, achId);
    env->functions->CallStaticVoidMethod(env, cls, midInc, achId, 1);
    env->functions->CallStaticVoidMethod(env, cls, midShowAch);
    env->functions->CallStaticVoidMethod(env, cls, midSubmit, achId, static_cast<jlong>(100));
    env->functions->CallStaticVoidMethod(env, cls, midShowLb, achId);
    env->functions->CallStaticVoidMethod(env, cls, midShowAllLb);

    EXPECT_TRUE(warnings.empty());
}

TEST(SavePersistenceTest, SandboxSaveDirectoryPreparesBinarySaveFilesAcrossReopen) {
    namespace fs = std::filesystem;
    const fs::path tempRoot =
        fs::temp_directory_path() / "inotia4_save_persistence_test";
    std::error_code ec;
    fs::remove_all(tempRoot, ec);
    fs::create_directories(tempRoot, ec);

    JniRuntime runtime;
    SandboxResourceConfig resCfg;
    resCfg.filesDir = tempRoot.generic_string();
    resCfg.packageName = "com.cyclameny.inotia4";
    auto registry = std::make_shared<SandboxResourceRegistry>(resCfg);
    RegisterSandboxJniHooks(runtime, registry);

    ASSERT_TRUE(registry->Resolver().EnsureUserPackageDir());

    JNIEnv* env = runtime.Env();
    jclass fnCls = env->functions->FindClass(env, "com/com2us/wrapper/function/CFunction");
    ASSERT_NE(fnCls, nullptr);
    jmethodID midUserDir =
        env->functions->GetStaticMethodID(env, fnCls, "getUserDir", "()Ljava/lang/String;");
    jmethodID midPkg =
        env->functions->GetStaticMethodID(env, fnCls, "getPackageName", "()Ljava/lang/String;");
    ASSERT_NE(midUserDir, nullptr);
    ASSERT_NE(midPkg, nullptr);

    const std::string userDir = runtime.GetStringUtf8(
        reinterpret_cast<jstring>(env->functions->CallStaticObjectMethod(env, fnCls, midUserDir)));
    const std::string pkg = runtime.GetStringUtf8(
        reinterpret_cast<jstring>(env->functions->CallStaticObjectMethod(env, fnCls, midPkg)));
    EXPECT_EQ(pkg, "com.cyclameny.inotia4");
    ASSERT_FALSE(userDir.empty());
    EXPECT_EQ(userDir.back(), '/');

    // Mirror SAVE_SaveDataAsNameAndKey temp-write + rename atomic persistence under <userDir><pkg>/.
    const fs::path slotDir = fs::path(userDir + pkg) / "b88b73c3bc7bfab02fa7870d46e05253";
    fs::create_directories(slotDir, ec);
    const fs::path tmpSave = slotDir / "save0.dat.tmp";
    const fs::path finalSave = slotDir / "save0.dat";
    const std::vector<uint8_t> kBinarySavePayload{'S', 'A', 'V', 'E', 0x01, 0x00, 0x7F, 0xFF};

    {
        std::ofstream out(tmpSave, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(out.is_open());
        out.write(
            reinterpret_cast<const char*>(kBinarySavePayload.data()),
            static_cast<std::streamsize>(kBinarySavePayload.size()));
    }
    fs::rename(tmpSave, finalSave, ec);
    ASSERT_FALSE(ec);

    std::ifstream in(finalSave, std::ios::binary);
    ASSERT_TRUE(in.is_open());
    const std::vector<uint8_t> reloaded(
        (std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(reloaded, kBinarySavePayload);

    fs::remove_all(tempRoot, ec);
}

TEST(ExitPromptBridgeTest, OpensPopupDispatchesNativeExitCbAndRequestsAppExitZeroUnimpl) {
    JniRuntime runtime;
    std::vector<std::string> warnings;
    AttachWarningCollector(runtime, &warnings);

    SilentAudioBackend audio;
    GameController controller;
    ASSERT_NE(controller.ExitPrompt(), nullptr);

    GameControllerConfig cfg;
    cfg.filesDir = "/data/storage/el2/base/haps/entry/files";
    cfg.packageName = "com.cyclameny.inotia4";
    cfg.width = 1080;
    cfg.height = 600;

    std::string bootErr;
    ASSERT_TRUE(controller.Boot(
        cfg,
        runtime,
        audio,
        [](std::string_view n) -> void* { return LookupFakeGameSymbols(n); },
        [](std::string*) { return true; },
        {},
        &bootErr))
        << bootErr;
    warnings.clear();

    JNIEnv* env = runtime.Env();
    jclass wrapperCls = env->functions->FindClass(env, "com/com2us/wrapper/WrapperUserDefined");
    ASSERT_NE(wrapperCls, nullptr);
    jmethodID midExitPopup = env->functions->GetStaticMethodID(
        env,
        wrapperCls,
        "ExitPopup",
        "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V");
    ASSERT_NE(midExitPopup, nullptr);

    jstring title = env->functions->NewStringUTF(env, u8"艾诺迪亚4");
    jstring message = env->functions->NewStringUTF(env, u8"是否结束游戏？");
    jstring buttons = env->functions->NewStringUTF(env, u8"是|否");
    env->functions->CallStaticVoidMethod(env, wrapperCls, midExitPopup, title, message, buttons);

    const auto snap = controller.ExitPrompt()->CurrentPrompt();
    ASSERT_TRUE(snap.active);
    EXPECT_FALSE(snap.exitRequested);
    EXPECT_EQ(snap.title, std::string(u8"艾诺迪亚4"));
    EXPECT_EQ(snap.message, std::string(u8"是否结束游戏？"));
    EXPECT_EQ(snap.buttonLabels, std::string(u8"是|否"));
    const std::string json = inotia4::bridge::jni_bridge::ExitPromptBridge::FormatPromptSnapshotJson(snap);
    EXPECT_NE(json.find("\"title\":\"艾诺迪亚4\""), std::string::npos);

    // Cancelling clears prompt without queueing nativeExitCB.
    EXPECT_TRUE(controller.ExitPrompt()->SubmitResult(snap.requestId, false));
    EXPECT_FALSE(controller.ExitPrompt()->CurrentPrompt().active);
    EXPECT_EQ(controller.ExitPrompt()->PendingCallbackCount(), 0u);

    // Reopen and confirm; TickFrame drains nativeExitCB and invokes game callback.
    env->functions->CallStaticVoidMethod(env, wrapperCls, midExitPopup, title, message, buttons);
    const auto snap2 = controller.ExitPrompt()->CurrentPrompt();
    ASSERT_TRUE(snap2.active);
    EXPECT_TRUE(controller.ExitPrompt()->SubmitResult(snap2.requestId, true));
    EXPECT_TRUE(controller.ConsumeRenderRequested());

    CapturedCallbacks cap;
    g_captured = &cap;
    ASSERT_TRUE(controller.TickFrame());
    EXPECT_EQ(cap.exitCbCalls, 1);
    g_captured = nullptr;

    // CWrapperKernel.onExitApplication() (actual libgame.so target) marks exitRequested = true.
    jclass kernelCls = env->functions->FindClass(env, "com/com2us/wrapper/kernel/CWrapperKernel");
    ASSERT_NE(kernelCls, nullptr);
    jmethodID midKernelOnExit = env->functions->GetStaticMethodID(env, kernelCls, "onExitApplication", "()V");
    ASSERT_NE(midKernelOnExit, nullptr);
    env->functions->CallStaticVoidMethod(env, kernelCls, midKernelOnExit);
    EXPECT_TRUE(controller.ExitPrompt()->CurrentPrompt().exitRequested);

    // CFunction.onExitApplication() compatibility alias also marks exitRequested = true.
    jclass fnCls = env->functions->FindClass(env, "com/com2us/wrapper/function/CFunction");
    ASSERT_NE(fnCls, nullptr);
    jmethodID midOnExit = env->functions->GetStaticMethodID(env, fnCls, "onExitApplication", "()V");
    ASSERT_NE(midOnExit, nullptr);
    env->functions->CallStaticVoidMethod(env, fnCls, midOnExit);
    EXPECT_TRUE(controller.ExitPrompt()->CurrentPrompt().exitRequested);
    EXPECT_TRUE(warnings.empty()) << (warnings.empty() ? "" : warnings.front());
}

} // namespace
