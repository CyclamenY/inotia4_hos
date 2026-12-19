#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "bridge/audio/audio_stub.h"
#include "bridge/bionic_compat/bionic_compat_core.h"
#include "bridge/jni_bridge/cresource_hooks.h"
#include "bridge/jni_bridge/jni_runtime.h"
#include "bridge/jni_bridge/jni_types.h"
#include "runtime/event_ring_buffer.h"
#include "runtime/game_controller.h"

namespace {

namespace fs = std::filesystem;

using inotia4::bridge::audio::SilentAudioBackend;
using inotia4::bridge::bionic_compat::ClearSandboxPathTranslators;
using inotia4::bridge::bionic_compat::SetSandboxPathTranslators;
using inotia4::bridge::bionic_compat::TranslateSandboxFilePath;
using inotia4::bridge::bionic_compat::TranslateSandboxStatfsPath;
using namespace inotia4::bridge::jni_bridge;
using namespace inotia4::runtime;

struct TempSandboxDir {
    fs::path root;

    explicit TempSandboxDir(const std::string& name) {
        root = fs::temp_directory_path() / ("inotia4_test_" + name);
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root, ec);
    }

    ~TempSandboxDir() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    void WriteFile(const std::string& rel, const std::string& contents) const {
        const fs::path full = root / rel;
        fs::create_directories(full.parent_path());
        std::ofstream ofs(full, std::ios::binary);
        ofs.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    }
};

uint16_t ReadBigEndianU16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

// --- EventRingBuffer tests ---

TEST(EventRingBufferTest, EncodesBigEndianTouchSlotsAndAdvancesMetaIndices) {
    std::array<uint8_t, kEventMetaBufferSize> meta{};
    std::array<uint8_t, kEventRingBufferSize> ring{};

    EventRingBuffer queue;
    ASSERT_TRUE(queue.Attach(meta.data(), meta.size(), ring.data(), ring.size()));
    EXPECT_TRUE(queue.IsAttached());
    EXPECT_EQ(queue.PendingCount(), 0);

    ASSERT_TRUE(queue.PushTouchEvent(TouchAction::kDown, 1024, 512, 0, 1));
    ASSERT_TRUE(queue.PushTouchEvent(TouchAction::kMove, 1100, 520, 0, 1));
    ASSERT_TRUE(queue.PushTouchEvent(TouchAction::kUp, 1100, 520, 0, 1));
    EXPECT_EQ(queue.PendingCount(), 3);

    int64_t writeIdx = -1;
    int64_t readIdx = -1;
    std::memcpy(&writeIdx, meta.data(), sizeof(writeIdx));
    std::memcpy(&readIdx, meta.data() + 8, sizeof(readIdx));
    EXPECT_EQ(writeIdx, 3);
    EXPECT_EQ(readIdx, 0);

    // Slot 0: Down (1) at (1024, 512)
    EXPECT_EQ(ReadBigEndianU16(ring.data() + 0), 1u);
    EXPECT_EQ(ReadBigEndianU16(ring.data() + 2), 1024u);
    EXPECT_EQ(ReadBigEndianU16(ring.data() + 4), 512u);
    EXPECT_EQ(ring[6], 0u);
    EXPECT_EQ(ring[7], 1u);

    // Slot 1: Move (2) at (1100, 520)
    EXPECT_EQ(ReadBigEndianU16(ring.data() + 8), 2u);
    EXPECT_EQ(ReadBigEndianU16(ring.data() + 10), 1100u);
    EXPECT_EQ(ReadBigEndianU16(ring.data() + 12), 520u);

    // Slot 2: Up (3)
    EXPECT_EQ(ReadBigEndianU16(ring.data() + 16), 3u);

    // Clamps out-of-range negative coordinates safely to 0.
    ASSERT_TRUE(queue.PushTouchEvent(TouchAction::kDown, -40, 70000, 2, 2));
    EXPECT_EQ(ReadBigEndianU16(ring.data() + 24 + 2), 0u);
    EXPECT_EQ(ReadBigEndianU16(ring.data() + 24 + 4), 65535u);
    EXPECT_EQ(ring[24 + 6], 2u);
    EXPECT_EQ(ring[24 + 7], 2u);

    queue.Clear();
    EXPECT_EQ(queue.PendingCount(), 0);
}

TEST(EventRingBufferTest, DropsWhenFullWithoutOverwritingUnreadSlot) {
    std::array<uint8_t, kEventMetaBufferSize> meta{};
    std::array<uint8_t, kEventRingBufferSize> ring{};

    EventRingBuffer queue;
    ASSERT_TRUE(queue.Attach(meta.data(), meta.size(), ring.data(), ring.size()));

    // Capacity is 256; ring buffer keeps 1 slot empty to distinguish full vs empty.
    for (int i = 0; i < kEventRingCapacity - 1; ++i) {
        ASSERT_TRUE(queue.PushTouchEvent(TouchAction::kMove, i, i + 1, 0, 1));
    }
    EXPECT_EQ(queue.PendingCount(), kEventRingCapacity - 1);
    EXPECT_FALSE(queue.PushTouchEvent(TouchAction::kUp, 999, 999, 0, 1));

    // Simulate consumer advancing readIdx by 1 -> next push succeeds and wraps to slot 255.
    const int64_t newReadIdx = 1;
    std::memcpy(meta.data() + 8, &newReadIdx, sizeof(newReadIdx));
    EXPECT_TRUE(queue.PushTouchEvent(TouchAction::kUp, 777, 888, 0, 1));
    EXPECT_EQ(ReadBigEndianU16(ring.data() + 255 * 8), 3u);
    EXPECT_EQ(ReadBigEndianU16(ring.data() + 255 * 8 + 2), 777u);
}

// --- CResource & sandbox path resolution tests ---

TEST(SandboxResourceTest, ResolvesAssetsWithDisguisedJpgSuffixAndOpensViaCResource) {
    TempSandboxDir sandbox("cresource");
    sandbox.WriteFile("assets/common/game_res/font.fnt.jpg", "FONT_DATA_BYTES");
    sandbox.WriteFile("assets/common/game_res/Default.png.jpg", "PNG_BYTES");
    sandbox.WriteFile("assets/common/game_res/raw.dat", "RAW_BYTES");

    SandboxResourceConfig cfg;
    cfg.filesDir = sandbox.root.generic_string();
    cfg.packageName = "com.cyclameny.inotia4";

    auto registry = std::make_shared<SandboxResourceRegistry>(cfg);
    JniRuntime rt;
    RegisterSandboxJniHooks(rt, registry);
    auto* env = rt.Env();

    // User package directory created automatically for save files.
    EXPECT_TRUE(fs::is_directory(sandbox.root / "com.cyclameny.inotia4"));

    // Reject path traversal.
    EXPECT_TRUE(registry->Resolver().ResolveAssetPath("../secret.txt").empty());
    EXPECT_TRUE(registry->Resolver().ResolveAssetPath("game_res/../../secret.txt").empty());

    // Resolves both explicit and implicit game_res/ paths with .jpg fallback.
    EXPECT_FALSE(registry->Resolver().ResolveAssetPath("game_res/font.fnt").empty());
    EXPECT_FALSE(registry->Resolver().ResolveAssetPath("font.fnt").empty());
    EXPECT_FALSE(registry->Resolver().ResolveAssetPath("/common/game_res/Default.png").empty());
    EXPECT_FALSE(registry->Resolver().ResolveAssetPath("raw.dat").empty());

    // Android mode-3 sdcard resource path translation + statfs translation.
    const std::string translated = registry->Resolver().TranslateAndroidPath(
        "/sdcard/Android/data/com.cyclameny.inotia4/files/resources/common//font.fnt");
    EXPECT_FALSE(translated.empty());
    EXPECT_NE(translated.find("font.fnt.jpg"), std::string::npos);

    SetSandboxPathTranslators(
        [registry](std::string_view p) { return registry->Resolver().TranslateAndroidPath(p); },
        [registry](std::string_view p) { return registry->Resolver().TranslateStatfsPath(p); });
    EXPECT_EQ(
        TranslateSandboxFilePath(
            "/sdcard/Android/data/com.cyclameny.inotia4/files/resources/common//Default.png"),
        registry->Resolver().ResolveAssetPath("Default.png"));
    EXPECT_EQ(TranslateSandboxStatfsPath("/data/"), sandbox.root.generic_string());
    ClearSandboxPathTranslators();

    // Verify CResource.getFileDescriptorFromAsset / closeFileDescriptor / closeFileDescriptorAll.
    jclass resCls = env->functions->FindClass(env, "com/com2us/wrapper/function/CResource");
    ASSERT_NE(resCls, nullptr);
    jmethodID getFdMid = env->functions->GetStaticMethodID(
        env, resCls, "getFileDescriptorFromAsset", "(Ljava/lang/String;[I)Ljava/io/FileDescriptor;");
    jmethodID closeFdMid = env->functions->GetStaticMethodID(
        env, resCls, "closeFileDescriptor", "(Ljava/lang/String;)V");
    jmethodID closeAllMid = env->functions->GetStaticMethodID(
        env, resCls, "closeFileDescriptorAll", "()V");

    jstring assetPath = env->functions->NewStringUTF(env, "game_res/font.fnt");
    jintArray outMeta = env->functions->NewIntArray(env, 2);
    jobject fdObj = env->functions->CallStaticObjectMethod(env, resCls, getFdMid, assetPath, outMeta);
    ASSERT_NE(fdObj, nullptr);

    jint metaVals[2]{-1, -1};
    env->functions->GetIntArrayRegion(env, outMeta, 0, 2, metaVals);
    EXPECT_EQ(metaVals[0], 0);
    EXPECT_EQ(metaVals[1], 15); // "FONT_DATA_BYTES"
    EXPECT_GE(rt.GetFileDescriptorFd(fdObj), 0);
    EXPECT_EQ(registry->OpenFdCount(), 1u);

    // Opening the same asset again keeps the first fd valid until closeFileDescriptor().
    jobject secondFdObj = env->functions->CallStaticObjectMethod(
        env, resCls, getFdMid, assetPath, outMeta);
    ASSERT_NE(secondFdObj, nullptr);
    EXPECT_NE(rt.GetFileDescriptorFd(secondFdObj), rt.GetFileDescriptorFd(fdObj));
    EXPECT_EQ(registry->OpenFdCount(), 2u);

    env->functions->CallStaticVoidMethod(env, resCls, closeFdMid, assetPath);
    EXPECT_EQ(registry->OpenFdCount(), 0u);

    // Missing asset returns null FileDescriptor and writes length = -1.
    jstring missingPath = env->functions->NewStringUTF(env, "nonexistent.dat");
    jobject missingFd = env->functions->CallStaticObjectMethod(
        env, resCls, getFdMid, missingPath, outMeta);
    EXPECT_EQ(missingFd, nullptr);
    env->functions->GetIntArrayRegion(env, outMeta, 0, 2, metaVals);
    EXPECT_EQ(metaVals[1], -1);

    // Verify CFunction.getUserDir / getPackageName.
    jclass fnCls = env->functions->FindClass(env, "com/com2us/wrapper/function/CFunction");
    jmethodID getUserDirMid = env->functions->GetStaticMethodID(
        env, fnCls, "getUserDir", "()Ljava/lang/String;");
    jmethodID getPkgMid = env->functions->GetStaticMethodID(
        env, fnCls, "getPackageName", "()Ljava/lang/String;");
    jstring userDirStr = reinterpret_cast<jstring>(
        env->functions->CallStaticObjectMethod(env, fnCls, getUserDirMid));
    jstring pkgStr = reinterpret_cast<jstring>(
        env->functions->CallStaticObjectMethod(env, fnCls, getPkgMid));
    EXPECT_EQ(rt.GetStringUtf8(userDirStr), sandbox.root.generic_string() + "/");
    EXPECT_EQ(rt.GetStringUtf8(pkgStr), "com.cyclameny.inotia4");

    env->functions->CallStaticVoidMethod(env, resCls, closeAllMid);
    env->functions->PopLocalFrame(env, nullptr);
}

// --- GameController boot order & lifecycle tests ---

namespace {

struct MockGameVmState {
    std::vector<std::string> calls;
    std::vector<std::string> initWrapperClasses;
    jint tzOffset = 0;
    int screenArgs[6]{};
    int safeInsets[4]{};
    int reapplySize[2]{};
    int fontDims[3]{};
    int eventCount = 0;
    int eventElemSize = 0;
    void* eventMetaPtr = nullptr;
    void* eventRingPtr = nullptr;
    int processCalls = 0;
    int pauseCalls = 0;
    int resumeCalls = 0;
    int surfaceRecreatedCalls = 0;
    int destroyCalls = 0;
    std::string lastCWrapperClassObj;
};

MockGameVmState* g_vm = nullptr;

jint MockJniOnLoad(JavaVM*, void*) {
    g_vm->calls.emplace_back("JNI_OnLoad");
    return JNI_VERSION_1_6;
}
void MockSetClass(JNIEnv*, jclass) {
    g_vm->calls.emplace_back("CWrapper.nativeSetClass");
}
void MockWrapperInit(JNIEnv* env, jobject thiz, jstring clsStr) {
    const char* raw = env->functions->GetStringUTFChars(env, clsStr, nullptr);
    const std::string name = raw != nullptr ? raw : "";
    env->functions->ReleaseStringUTFChars(env, clsStr, raw);
    jclass objCls = env->functions->GetObjectClass(env, thiz);
    if (objCls != nullptr) {
        env->functions->DeleteLocalRef(env, objCls);
    }
    g_vm->initWrapperClasses.push_back(name);
    g_vm->calls.push_back("CWrapper.nativeInitialize:" + name);
}
void MockWrapperFinalize(JNIEnv*, jobject, jstring) {
    g_vm->calls.emplace_back("CWrapper.nativeFinalize");
}
void MockDataInit(JNIEnv*, jobject, jint tz) {
    g_vm->tzOffset = tz;
    g_vm->calls.emplace_back("CWrapperData.nativeInitialize");
}
void MockSetScreenSize(JNIEnv*, jobject, jint w, jint h, jint sw, jint sh, jint lw, jint lh) {
    g_vm->screenArgs[0] = w; g_vm->screenArgs[1] = h;
    g_vm->screenArgs[2] = sw; g_vm->screenArgs[3] = sh;
    g_vm->screenArgs[4] = lw; g_vm->screenArgs[5] = lh;
    g_vm->calls.emplace_back("CWrapperData.nativeSetScreenSize");
}
void MockDataFinalize(JNIEnv*, jobject) {
    g_vm->calls.emplace_back("CWrapperData.nativeFinalize");
}
void MockCommonInit(JNIEnv*, jclass) {
    g_vm->calls.emplace_back("CCommonAPI.nativeInitialize");
}
void MockCommonUninit(JNIEnv*, jclass) {
    g_vm->calls.emplace_back("CCommonAPI.nativeUninitialize");
}
void MockFontInit(JNIEnv*, jobject, jintArray, jint w, jint h, jint flag) {
    g_vm->fontDims[0] = w; g_vm->fontDims[1] = h; g_vm->fontDims[2] = flag;
    g_vm->calls.emplace_back("CFont.nativeFontInitialize");
}
void MockEventInit(JNIEnv* env, jobject, jobject metaBuf, jobject ringBuf, jint elemSize, jint count) {
    g_vm->eventMetaPtr = env->functions->GetDirectBufferAddress(env, metaBuf);
    g_vm->eventRingPtr = env->functions->GetDirectBufferAddress(env, ringBuf);
    g_vm->eventElemSize = elemSize;
    g_vm->eventCount = count;
    g_vm->calls.emplace_back("CEventHandler.nativeEventHandlerInitialize");
}
void MockEventRemoveAll(JNIEnv*, jobject) {
    g_vm->calls.emplace_back("CEventHandler.nativeRemoveAll");
}
void MockSensorInit(JNIEnv*, jobject, jfloatArray) {
    g_vm->calls.emplace_back("CSensor.nativeSensorInitialize");
}
void MockSafeInsets(JNIEnv*, jclass, jint l, jint t, jint r, jint b) {
    g_vm->safeInsets[0] = l; g_vm->safeInsets[1] = t;
    g_vm->safeInsets[2] = r; g_vm->safeInsets[3] = b;
    g_vm->calls.emplace_back("CWrapperKernel.nativeSetSafeInsets");
}
void MockReapplySize(JNIEnv*, jclass, jint w, jint h) {
    g_vm->reapplySize[0] = w; g_vm->reapplySize[1] = h;
    g_vm->calls.emplace_back("CWrapperKernel.nativeReapplyScreenSize");
}
void MockKernelStart(JNIEnv*, jclass) {
    g_vm->calls.emplace_back("CWrapperKernel.nativeStart");
}
void MockKernelStartClet(JNIEnv*, jclass) {
    g_vm->calls.emplace_back("CWrapperKernel.nativeStartClet");
}
void MockKernelProcess(JNIEnv*, jclass) {
    ++g_vm->processCalls;
}
void MockKernelOnSizeChanged(JNIEnv*, jclass) {
    g_vm->calls.emplace_back("CWrapperKernel.nativeOnScreenSizeChanged");
}
void MockKernelSurfaceRecreated(JNIEnv*, jclass) {
    ++g_vm->surfaceRecreatedCalls;
    g_vm->calls.emplace_back("CWrapperKernel.nativeSurfaceRecreated");
}
void MockKernelPause(JNIEnv*, jclass) {
    ++g_vm->pauseCalls;
    g_vm->calls.emplace_back("CWrapperKernel.nativePause");
}
void MockKernelPauseClet(JNIEnv*, jclass) {
    g_vm->calls.emplace_back("CWrapperKernel.nativePauseClet");
}
void MockKernelResume(JNIEnv*, jclass) {
    ++g_vm->resumeCalls;
    g_vm->calls.emplace_back("CWrapperKernel.nativeResume");
}
void MockKernelResumeClet(JNIEnv*, jclass) {
    g_vm->calls.emplace_back("CWrapperKernel.nativeResumeClet");
}
void MockKernelDestroy(JNIEnv*, jclass) {
    ++g_vm->destroyCalls;
    g_vm->calls.emplace_back("CWrapperKernel.nativeDestroy");
}
void MockKernelDestroyClet(JNIEnv*, jclass) {
    g_vm->calls.emplace_back("CWrapperKernel.nativeDestroyClet");
}
void MockHubInit(JNIEnv* env, jclass hubCls) {
    EXPECT_NE(env, nullptr);
    EXPECT_NE(hubCls, nullptr);
    g_vm->calls.emplace_back("HubBridge.callCSHubInitialize");
}
void MockActiveUserInit(JNIEnv* env, jobject activeUser, jobject userAgree) {
    EXPECT_NE(env, nullptr);
    EXPECT_NE(activeUser, nullptr);
    EXPECT_NE(userAgree, nullptr);
    inotia4::bridge::jni_bridge::JavaVM* vm = nullptr;
    EXPECT_EQ(env->functions->GetJavaVM(env, &vm), 0);
    EXPECT_NE(vm, nullptr);
    g_vm->calls.emplace_back("ActiveUser.jniInitialize");
}
void MockInAppV4Init(JNIEnv* env, jclass iapCls, jobject iapObj) {
    EXPECT_NE(env, nullptr);
    EXPECT_NE(iapCls, nullptr);
    EXPECT_NE(iapObj, nullptr);
    g_vm->calls.emplace_back("InAppV4.jniInAppV4Initialize");
}
void MockMercuryInit(JNIEnv* env, jobject mercuryObj) {
    EXPECT_NE(env, nullptr);
    EXPECT_NE(mercuryObj, nullptr);
    g_vm->calls.emplace_back("Mercury.nativeMercuryInitialize");
}

std::unordered_map<std::string, void*> BuildMockSymbolMap() {
    return {
        {"JNI_OnLoad", reinterpret_cast<void*>(&MockJniOnLoad)},
        {"Java_com_com2us_wrapper_kernel_CWrapper_nativeSetClass", reinterpret_cast<void*>(&MockSetClass)},
        {"Java_com_com2us_wrapper_kernel_CWrapper_nativeInitialize", reinterpret_cast<void*>(&MockWrapperInit)},
        {"Java_com_com2us_wrapper_kernel_CWrapper_nativeFinalize", reinterpret_cast<void*>(&MockWrapperFinalize)},
        {"Java_com_com2us_wrapper_kernel_CWrapperData_nativeInitialize", reinterpret_cast<void*>(&MockDataInit)},
        {"Java_com_com2us_wrapper_kernel_CWrapperData_nativeSetScreenSize", reinterpret_cast<void*>(&MockSetScreenSize)},
        {"Java_com_com2us_wrapper_kernel_CWrapperData_nativeFinalize", reinterpret_cast<void*>(&MockDataFinalize)},
        {"Java_com_com2us_wrapper_common_CCommonAPI_nativeInitialize", reinterpret_cast<void*>(&MockCommonInit)},
        {"Java_com_com2us_wrapper_common_CCommonAPI_nativeUninitialize", reinterpret_cast<void*>(&MockCommonUninit)},
        {"Java_com_com2us_wrapper_font_CFont_nativeFontInitialize", reinterpret_cast<void*>(&MockFontInit)},
        {"Java_com_com2us_wrapper_kernel_CEventHandler_nativeEventHandlerInitialize", reinterpret_cast<void*>(&MockEventInit)},
        {"Java_com_com2us_wrapper_kernel_CEventHandler_nativeRemoveAll", reinterpret_cast<void*>(&MockEventRemoveAll)},
        {"Java_com_com2us_wrapper_sensor_CSensor_nativeSensorInitialize", reinterpret_cast<void*>(&MockSensorInit)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeSetSafeInsets", reinterpret_cast<void*>(&MockSafeInsets)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeReapplyScreenSize", reinterpret_cast<void*>(&MockReapplySize)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeStart", reinterpret_cast<void*>(&MockKernelStart)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeStartClet", reinterpret_cast<void*>(&MockKernelStartClet)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeProcess", reinterpret_cast<void*>(&MockKernelProcess)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeOnScreenSizeChanged", reinterpret_cast<void*>(&MockKernelOnSizeChanged)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeSurfaceRecreated", reinterpret_cast<void*>(&MockKernelSurfaceRecreated)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativePause", reinterpret_cast<void*>(&MockKernelPause)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativePauseClet", reinterpret_cast<void*>(&MockKernelPauseClet)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeResume", reinterpret_cast<void*>(&MockKernelResume)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeResumeClet", reinterpret_cast<void*>(&MockKernelResumeClet)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeDestroy", reinterpret_cast<void*>(&MockKernelDestroy)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeDestroyClet", reinterpret_cast<void*>(&MockKernelDestroyClet)},
    };
}

} // namespace

TEST(GameControllerTest, DrivesExactBootSequenceLifecycleAndTouchEvents) {
    TempSandboxDir sandbox("controller");
    MockGameVmState vmState;
    g_vm = &vmState;

    const auto symMap = BuildMockSymbolMap();
    JniRuntime rt;
    SilentAudioBackend audio;

    GameControllerConfig cfg;
    cfg.filesDir = sandbox.root.generic_string();
    cfg.packageName = "com.cyclameny.inotia4";
    cfg.width = 2848;
    cfg.height = 1320;
    cfg.safeInsets = {10, 20, 30, 40};
    cfg.tzRawOffsetMs = 28800000;

    GameController controller;
    EXPECT_EQ(controller.State(), GameLifecycleState::kUnloaded);

    std::string err;
    ASSERT_TRUE(controller.Boot(
        cfg,
        rt,
        audio,
        [&](std::string_view name) -> void* {
            auto it = symMap.find(std::string(name));
            return it != symMap.end() ? it->second : nullptr;
        },
        [&](std::string*) {
            vmState.calls.emplace_back("RunInitArray");
            return true;
        },
        {},
        &err)) << err;

    EXPECT_EQ(controller.State(), GameLifecycleState::kRunning);
    EXPECT_TRUE(audio.Snapshot().initialized);
    EXPECT_EQ(rt.ActiveGlobalRefCount(), 4u); // font, metaBuf, ringBuf, sensor
    EXPECT_EQ(rt.ActiveLocalRefCount(), 0u);

    // Verify exact startup order per docs/loader_and_abi.md §4.
    std::vector<std::string> expectedOrder = {
        "RunInitArray",
        "JNI_OnLoad",
        "CWrapper.nativeSetClass",
    };
    for (const char* cls : kWrapperClassNames) {
        expectedOrder.push_back(std::string("CWrapper.nativeInitialize:") + cls);
    }
    expectedOrder.insert(expectedOrder.end(), {
        "CWrapperData.nativeInitialize",
        "CWrapperData.nativeSetScreenSize",
        "CCommonAPI.nativeInitialize",
        "CFont.nativeFontInitialize",
        "CEventHandler.nativeEventHandlerInitialize",
        "CSensor.nativeSensorInitialize",
        "CWrapperKernel.nativeSetSafeInsets",
        "CWrapperKernel.nativeReapplyScreenSize",
        "CWrapperKernel.nativeStart",
        "CWrapperKernel.nativeStartClet",
    });
    EXPECT_EQ(vmState.calls, expectedOrder);
    EXPECT_EQ(vmState.initWrapperClasses.size(), 12u);
    EXPECT_EQ(vmState.tzOffset, 28800000);
    EXPECT_EQ(vmState.screenArgs[0], 2848);
    EXPECT_EQ(vmState.screenArgs[1], 1320);
    EXPECT_EQ(vmState.safeInsets[0], 10);
    EXPECT_EQ(vmState.safeInsets[3], 40);
    EXPECT_EQ(vmState.reapplySize[0], 2848);
    EXPECT_EQ(vmState.reapplySize[1], 1320);
    EXPECT_EQ(vmState.eventCount, 256);
    EXPECT_EQ(vmState.eventElemSize, 8);
    EXPECT_NE(vmState.eventMetaPtr, nullptr);
    EXPECT_NE(vmState.eventRingPtr, nullptr);

    // Per-frame tick & touch injection while Running.
    EXPECT_TRUE(controller.TickFrame());
    EXPECT_TRUE(controller.TickFrame());
    EXPECT_EQ(controller.FrameCount(), 2u);
    EXPECT_EQ(vmState.processCalls, 2);

    ASSERT_TRUE(controller.PushTouchEvent(TouchAction::kDown, 500, 300, 0, 1));
    const auto* ringBytes = static_cast<const uint8_t*>(vmState.eventRingPtr);
    EXPECT_EQ(ReadBigEndianU16(ringBytes + 0), 1u);
    EXPECT_EQ(ReadBigEndianU16(ringBytes + 2), 500u);
    EXPECT_EQ(ReadBigEndianU16(ringBytes + 4), 300u);

    // Pause -> TickFrame & PushTouchEvent are gated -> Resume -> SurfaceRecreated.
    controller.OnPause();
    EXPECT_EQ(controller.State(), GameLifecycleState::kPaused);
    EXPECT_TRUE(audio.Snapshot().paused);
    EXPECT_FALSE(controller.TickFrame());
    EXPECT_FALSE(controller.PushTouchEvent(TouchAction::kDown, 10, 20, 0, 1));
    EXPECT_EQ(vmState.pauseCalls, 1);

    controller.OnResume();
    EXPECT_EQ(controller.State(), GameLifecycleState::kRunning);
    EXPECT_FALSE(audio.Snapshot().paused);
    EXPECT_TRUE(controller.TickFrame());
    EXPECT_EQ(vmState.resumeCalls, 1);
    EXPECT_EQ(vmState.processCalls, 3);

    controller.OnSurfaceRecreated(1920, 1080);
    EXPECT_EQ(vmState.surfaceRecreatedCalls, 1);
    EXPECT_EQ(vmState.reapplySize[0], 1920);
    EXPECT_EQ(vmState.reapplySize[1], 1080);

    // Destroy releases all global refs and shuts down audio cleanly.
    controller.OnDestroy();
    EXPECT_EQ(controller.State(), GameLifecycleState::kDestroyed);
    EXPECT_EQ(vmState.destroyCalls, 1);
    EXPECT_EQ(rt.ActiveGlobalRefCount(), 0u);
    EXPECT_FALSE(audio.Snapshot().initialized);
    g_vm = nullptr;
}

TEST(GameControllerTest, FailsCleanlyWhenCriticalSymbolsMissing) {
    TempSandboxDir sandbox("missing_syms");
    JniRuntime rt;
    SilentAudioBackend audio;

    GameControllerConfig cfg;
    cfg.filesDir = sandbox.root.generic_string();

    GameController controller;
    std::string err;
    EXPECT_FALSE(controller.Boot(
        cfg,
        rt,
        audio,
        [](std::string_view) -> void* { return nullptr; },
        {},
        {},
        &err));
    EXPECT_EQ(controller.State(), GameLifecycleState::kFailed);
    EXPECT_FALSE(err.empty());
}

TEST(GameControllerTest, SeedsOfflineSdkJavaRefsBeforeNativeStart) {
    TempSandboxDir sandbox("sdk_refs");
    MockGameVmState vmState;
    g_vm = &vmState;

    auto symMap = BuildMockSymbolMap();
    symMap["Java_com_com2us_peppermint_HubBridge_callCSHubInitialize"] =
        reinterpret_cast<void*>(&MockHubInit);
    symMap["Java_com_com2us_module_activeuser_ActiveUser_jniInitialize"] =
        reinterpret_cast<void*>(&MockActiveUserInit);
    symMap["Java_com_com2us_module_inappv4_InAppV4_jniInAppV4Initialize"] =
        reinterpret_cast<void*>(&MockInAppV4Init);
    symMap["Java_com_com2us_module_mercury_Mercury_nativeMercuryInitialize"] =
        reinterpret_cast<void*>(&MockMercuryInit);

    JniRuntime rt;
    SilentAudioBackend audio;
    GameControllerConfig cfg;
    cfg.filesDir = sandbox.root.generic_string();

    GameController controller;
    std::string err;
    ASSERT_TRUE(controller.Boot(
        cfg,
        rt,
        audio,
        [&](std::string_view name) -> void* {
            auto it = symMap.find(std::string(name));
            return it != symMap.end() ? it->second : nullptr;
        },
        {},
        {},
        &err)) << err;

    // Core bound count remains limited to bound core exports (excludes SDK bypass table).
    EXPECT_EQ(controller.Entrypoints().BoundCoreCount(), 26u);
    EXPECT_EQ(rt.ActiveLocalRefCount(), 0u);

    auto findIndex = [&](std::string_view name) -> ptrdiff_t {
        auto it = std::find(vmState.calls.begin(), vmState.calls.end(), name);
        return it == vmState.calls.end() ? -1 : (it - vmState.calls.begin());
    };
    const ptrdiff_t startIdx = findIndex("CWrapperKernel.nativeStart");
    ASSERT_GT(startIdx, 0);
    for (const char* sdkStep : {
             "HubBridge.callCSHubInitialize",
             "ActiveUser.jniInitialize",
             "InAppV4.jniInAppV4Initialize",
             "Mercury.nativeMercuryInitialize",
         }) {
        const ptrdiff_t idx = findIndex(sdkStep);
        EXPECT_GE(idx, 0) << sdkStep;
        EXPECT_LT(idx, startIdx) << sdkStep;
    }

    controller.OnDestroy();
    g_vm = nullptr;
}

TEST(GameControllerTest, RenderRequestFlagTracksCGameManagerRequestRender) {
    TempSandboxDir sandbox("render_req");
    MockGameVmState vmState;
    g_vm = &vmState;
    auto symMap = BuildMockSymbolMap();

    JniRuntime rt;
    SilentAudioBackend audio;
    GameControllerConfig cfg;
    cfg.filesDir = sandbox.root.generic_string();

    GameController controller;
    std::string err;
    ASSERT_TRUE(controller.Boot(
        cfg,
        rt,
        audio,
        [&](std::string_view name) -> void* {
            auto it = symMap.find(std::string(name));
            return it != symMap.end() ? it->second : nullptr;
        },
        {},
        {},
        &err)) << err;

    EXPECT_FALSE(controller.ConsumeRenderRequested());

    JNIEnv* env = rt.Env();
    jclass gmCls = env->functions->FindClass(env, "com/com2us/wrapper/game/CGameManager");
    jmethodID reqMid = env->functions->GetMethodID(env, gmCls, "requestRender", "()V");
    env->functions->CallVoidMethod(env, nullptr, reqMid);

    EXPECT_TRUE(controller.ConsumeRenderRequested());
    EXPECT_FALSE(controller.ConsumeRenderRequested());

    controller.NotifyRenderRequested();
    EXPECT_TRUE(controller.ConsumeRenderRequested());

    controller.OnDestroy();
    g_vm = nullptr;
}

TEST(EventRingBufferTest, ScalesSurfaceTouchCoordsTo480x320EventSpace) {
    int32_t outX = -1;
    int32_t outY = -1;
    ScaleScreenTouchToEventSpace(1424, 1130, 2848, 1320, &outX, &outY);
    EXPECT_EQ(outX, 240);
    EXPECT_EQ(outY, 274);

    // Out-of-bounds surface touches clamp safely to [0..480, 0..320].
    ScaleScreenTouchToEventSpace(-50, 9999, 2848, 1320, &outX, &outY);
    EXPECT_EQ(outX, 0);
    EXPECT_EQ(outY, 320);

    // Zero or negative surface dimensions pass coordinates unchanged.
    ScaleScreenTouchToEventSpace(123, 456, 0, 0, &outX, &outY);
    EXPECT_EQ(outX, 123);
    EXPECT_EQ(outY, 456);
}

TEST(EventRingBufferTest, EncodesBigEndianKeyEventsAndBackKeyPair) {
    std::array<uint8_t, kEventMetaBufferSize> meta{};
    std::array<uint8_t, kEventRingBufferSize> ring{};

    EventRingBuffer queue;
    ASSERT_TRUE(queue.Attach(meta.data(), meta.size(), ring.data(), ring.size()));

    ASSERT_TRUE(queue.PushKeyEvent(KeyAction::kDown, kAndroidKeyCodeBack));
    ASSERT_TRUE(queue.PushKeyEvent(KeyAction::kUp, kAndroidKeyCodeBack));
    EXPECT_EQ(queue.PendingCount(), 2);

    // Slot 0: KEY_DOWN (4096) + KEYCODE_BACK (4), remaining bytes 0
    EXPECT_EQ(ReadBigEndianU16(ring.data() + 0), 4096u);
    EXPECT_EQ(ReadBigEndianU16(ring.data() + 2), 4u);
    EXPECT_EQ(ReadBigEndianU16(ring.data() + 4), 0u);
    EXPECT_EQ(ring[6], 0u);
    EXPECT_EQ(ring[7], 0u);

    // Slot 1: KEY_UP (4097) + KEYCODE_BACK (4), remaining bytes 0
    EXPECT_EQ(ReadBigEndianU16(ring.data() + 8), 4097u);
    EXPECT_EQ(ReadBigEndianU16(ring.data() + 10), 4u);
    EXPECT_EQ(ReadBigEndianU16(ring.data() + 12), 0u);
    EXPECT_EQ(ring[14], 0u);
    EXPECT_EQ(ring[15], 0u);
}

TEST(GameControllerTest, PushBackKeyEventQueuesPairOnlyWhileRunningAndRequestsRender) {
    TempSandboxDir sandbox("back_key");
    MockGameVmState vmState;
    g_vm = &vmState;
    auto symMap = BuildMockSymbolMap();

    JniRuntime rt;
    SilentAudioBackend audio;
    GameControllerConfig cfg;
    cfg.filesDir = sandbox.root.generic_string();

    GameController controller;
    EXPECT_FALSE(controller.PushBackKeyEvent());

    std::string err;
    ASSERT_TRUE(controller.Boot(
        cfg,
        rt,
        audio,
        [&](std::string_view name) -> void* {
            auto it = symMap.find(std::string(name));
            return it != symMap.end() ? it->second : nullptr;
        },
        {},
        {},
        &err)) << err;

    EXPECT_FALSE(controller.ConsumeRenderRequested());
    ASSERT_TRUE(controller.PushBackKeyEvent());
    EXPECT_TRUE(controller.ConsumeRenderRequested());

    const auto* ringBytes = static_cast<const uint8_t*>(vmState.eventRingPtr);
    EXPECT_EQ(ReadBigEndianU16(ringBytes + 0), 4096u);
    EXPECT_EQ(ReadBigEndianU16(ringBytes + 2), 4u);
    EXPECT_EQ(ReadBigEndianU16(ringBytes + 8), 4097u);
    EXPECT_EQ(ReadBigEndianU16(ringBytes + 10), 4u);

    controller.OnPause();
    EXPECT_FALSE(controller.PushBackKeyEvent());
    EXPECT_FALSE(controller.ConsumeRenderRequested());

    controller.OnDestroy();
    g_vm = nullptr;
}

TEST(GameControllerTest, PropagatesSafeInsetsClampsNegativesAndReappliesOnRecreated) {
    TempSandboxDir sandbox("safe_insets");
    MockGameVmState vmState;
    g_vm = &vmState;
    auto symMap = BuildMockSymbolMap();

    JniRuntime rt;
    SilentAudioBackend audio;
    GameControllerConfig cfg;
    cfg.filesDir = sandbox.root.generic_string();
    cfg.width = 2848;
    cfg.height = 1320;

    GameController controller;
    std::string err;
    ASSERT_TRUE(controller.Boot(
        cfg,
        rt,
        audio,
        [&](std::string_view name) -> void* {
            auto it = symMap.find(std::string(name));
            return it != symMap.end() ? it->second : nullptr;
        },
        {},
        {},
        &err)) << err;

    EXPECT_FALSE(controller.ConsumeRenderRequested());
    vmState.calls.clear();

    controller.SetSafeInsets(SafeInsets{-10, 48, 24, -4});
    EXPECT_EQ(vmState.safeInsets[0], 0);
    EXPECT_EQ(vmState.safeInsets[1], 48);
    EXPECT_EQ(vmState.safeInsets[2], 24);
    EXPECT_EQ(vmState.safeInsets[3], 0);
    EXPECT_TRUE(controller.ConsumeRenderRequested());
    EXPECT_EQ(controller.Config().safeInsets.left, 0);
    EXPECT_EQ(controller.Config().safeInsets.top, 48);
    EXPECT_EQ(controller.Config().safeInsets.right, 24);
    EXPECT_EQ(controller.Config().safeInsets.bottom, 0);

    // Repeating the clamped insets must be a no-op without re-invoking JNI.
    vmState.calls.clear();
    controller.SetSafeInsets(SafeInsets{0, 48, 24, 0});
    EXPECT_TRUE(vmState.calls.empty());
    EXPECT_FALSE(controller.ConsumeRenderRequested());

    // Surface recreation must reapply safe insets and request a redraw.
    vmState.safeInsets[0] = vmState.safeInsets[1] = vmState.safeInsets[2] = vmState.safeInsets[3] = -1;
    controller.OnSurfaceRecreated(2848, 1320);
    EXPECT_EQ(vmState.safeInsets[0], 0);
    EXPECT_EQ(vmState.safeInsets[1], 48);
    EXPECT_EQ(vmState.safeInsets[2], 24);
    EXPECT_EQ(vmState.safeInsets[3], 0);
    EXPECT_TRUE(controller.ConsumeRenderRequested());

    // Resuming from pause must also request a render frame.
    controller.OnPause();
    EXPECT_FALSE(controller.ConsumeRenderRequested());
    controller.OnResume();
    EXPECT_TRUE(controller.ConsumeRenderRequested());

    controller.OnDestroy();
    g_vm = nullptr;
}

TEST(GameControllerTest, BootsSoundRouterAndTearsDownHandlesOnDestroy) {
    TempSandboxDir sandbox("sound_controller");
    sandbox.WriteFile("assets/common/game_res/SOUND/BGM/BGM08.jpg", "OggS_BGM08");
    sandbox.WriteFile("assets/common/game_res/SOUND/SE/A_Skill_01.jpg", "OggS_SE01");

    MockGameVmState vmState;
    g_vm = &vmState;
    auto symMap = BuildMockSymbolMap();

    JniRuntime rt;
    SilentAudioBackend audio;
    GameControllerConfig cfg;
    cfg.filesDir = sandbox.root.generic_string();

    GameController controller;
    std::string err;
    ASSERT_TRUE(controller.Boot(
        cfg,
        rt,
        audio,
        [&](std::string_view name) -> void* {
            auto it = symMap.find(std::string(name));
            return it != symMap.end() ? it->second : nullptr;
        },
        {},
        {},
        &err)) << err;

    ASSERT_NE(controller.SoundRouter(), nullptr);
    JNIEnv* env = rt.Env();
    jclass sndCls = env->functions->FindClass(env, "com/com2us/wrapper/media/CSoundManager");
    jmethodID createMid = env->functions->GetMethodID(env, sndCls, "soundCreate", "(Ljava/lang/String;Z)I");
    jmethodID prepareMid = env->functions->GetMethodID(env, sndCls, "soundPrepare", "(I)Z");
    jmethodID playMid = env->functions->GetMethodID(env, sndCls, "soundPlay", "(IZ)Z");
    jmethodID setVolMid = env->functions->GetMethodID(env, sndCls, "soundSetVolume", "(II)Z");

    jstring bgmStr = env->functions->NewStringUTF(env, "SOUND/BGM/BGM08");
    const jint h = env->functions->CallIntMethod(env, nullptr, createMid, bgmStr, JNI_TRUE);
    ASSERT_GT(h, 0);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, prepareMid, h), JNI_TRUE);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, playMid, h, JNI_TRUE), JNI_TRUE);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, setVolMid, h, 60), JNI_TRUE);

    const auto snap = audio.Snapshot();
    EXPECT_TRUE(snap.bgmPlaying);
    EXPECT_TRUE(snap.bgmLooping);
    EXPECT_FLOAT_EQ(snap.bgmVolume, 0.6f);
    EXPECT_NE(snap.currentBgmTrack.find("SOUND/BGM/BGM08.jpg"), std::string::npos);
    EXPECT_EQ(snap.activeSoundHandles, 1u);
    EXPECT_EQ(controller.SoundRouter()->ActiveHandleCount(), 1u);

    controller.OnDestroy();
    EXPECT_EQ(controller.SoundRouter()->ActiveHandleCount(), 0u);
    EXPECT_FALSE(audio.Snapshot().initialized);
    EXPECT_EQ(env->functions->CallIntMethod(env, nullptr, createMid, bgmStr, JNI_TRUE), -1);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, playMid, h, JNI_TRUE), JNI_FALSE);

    env->functions->DeleteLocalRef(env, bgmStr);
    g_vm = nullptr;
}

} // namespace
