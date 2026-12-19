#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "bridge/audio/audio_stub.h"
#include "bridge/audio/sound_router.h"
#include "bridge/jni_bridge/cfont_hooks.h"
#include "bridge/jni_bridge/crypto_hash.h"
#include "bridge/jni_bridge/jni_entry_wrappers.h"
#include "bridge/jni_bridge/jni_inventory.h"
#include "bridge/jni_bridge/jni_runtime.h"
#include "bridge/jni_bridge/jni_types.h"
#include "bridge/jni_bridge/platform_hooks.h"
#include "bridge/jni_bridge/xml_string_store.h"

namespace {

using namespace inotia4::bridge::jni_bridge;

TEST(JniBridgeVmTest, VmGetEnvAttachDetachAndFunctionTableNonNull) {
    JniRuntime rt;
    JavaVM* vm = rt.Vm();
    ASSERT_NE(vm, nullptr);
    ASSERT_NE(vm->functions, nullptr);

    void* envPtr = nullptr;
    EXPECT_EQ(vm->functions->GetEnv(vm, &envPtr, JNI_VERSION_1_6), JNI_OK);
    EXPECT_EQ(envPtr, rt.Env());

    void* badEnv = reinterpret_cast<void*>(0x1234);
    EXPECT_EQ(vm->functions->GetEnv(vm, &badEnv, 0x00099999), JNI_EVERSION);
    EXPECT_EQ(badEnv, nullptr);

    void* attached = nullptr;
    EXPECT_EQ(vm->functions->AttachCurrentThread(vm, &attached, nullptr), JNI_OK);
    EXPECT_EQ(attached, rt.Env());
    EXPECT_EQ(vm->functions->AttachCurrentThreadAsDaemon(vm, &attached, nullptr), JNI_OK);
    EXPECT_EQ(vm->functions->DetachCurrentThread(vm), JNI_OK);

    JavaVM* roundtripVm = nullptr;
    EXPECT_EQ(rt.Env()->functions->GetJavaVM(rt.Env(), &roundtripVm), JNI_OK);
    EXPECT_EQ(roundtripVm, vm);
    EXPECT_EQ(rt.Env()->functions->GetVersion(rt.Env()), JNI_VERSION_1_6);

    // Every non-reserved slot in JNINativeInterface_ (slots 4..235) must be populated.
    const auto* const* slots = reinterpret_cast<const void* const*>(rt.Env()->functions);
    constexpr size_t kTotalSlots = sizeof(JNINativeInterface_) / sizeof(void*);
    for (size_t i = 4; i < kTotalSlots; ++i) {
        EXPECT_NE(slots[i], nullptr) << "Null JNINativeInterface_ slot at index " << i;
    }
}

TEST(JniBridgeInventoryTest, CoversAllTenFindClassTargetsAnd65Exports) {
    size_t classCount = 0;
    const auto* classes = GetFindClassTargets(&classCount);
    EXPECT_EQ(classCount, 10u);

    size_t coreCount = 0;
    const auto* core = GetCoreJniEntries(&coreCount);
    EXPECT_EQ(coreCount, 31u);

    size_t bypassCount = 0;
    const auto* bypass = GetSdkBypassEntries(&bypassCount);
    EXPECT_EQ(bypassCount, 34u);

    std::unordered_set<std::string> uniqueSymbols;
    for (size_t i = 0; i < coreCount; ++i) {
        EXPECT_EQ(ClassifyJniExport(core[i].symbolName), JniExportCategory::kCore);
        EXPECT_FALSE(IsOfflineBypassedSymbol(core[i].symbolName));
        EXPECT_TRUE(uniqueSymbols.insert(core[i].symbolName).second);
    }
    for (size_t i = 0; i < bypassCount; ++i) {
        EXPECT_EQ(ClassifyJniExport(bypass[i].symbolName), JniExportCategory::kOfflineBypass);
        EXPECT_TRUE(IsOfflineBypassedSymbol(bypass[i].symbolName));
        EXPECT_TRUE(uniqueSymbols.insert(bypass[i].symbolName).second);
    }
    EXPECT_EQ(uniqueSymbols.size(), 65u);

    JniRuntime rt;
    auto* env = rt.Env();
    for (size_t i = 0; i < classCount; ++i) {
        jclass cls = env->functions->FindClass(env, classes[i].className);
        EXPECT_NE(cls, nullptr) << "Missing built-in FindClass target: " << classes[i].className;
        env->functions->DeleteLocalRef(env, cls);
    }
    EXPECT_EQ(rt.ActiveLocalRefCount(), 0u);
}

TEST(JniBridgeFakeObjectsTest, StringsUtf8AndUtf16Roundtrip) {
    JniRuntime rt;
    auto* env = rt.Env();

    jstring s = env->functions->NewStringUTF(env, "Inotia4-\xE9\xB8\xBF\xE8\x92\x99");
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(rt.GetStringUtf8(s), "Inotia4-\xE9\xB8\xBF\xE8\x92\x99");
    EXPECT_EQ(env->functions->GetStringUTFLength(env, s), 14);
    EXPECT_EQ(env->functions->GetStringLength(env, s), 10);

    jboolean isCopy = JNI_TRUE;
    const char* utfChars = env->functions->GetStringUTFChars(env, s, &isCopy);
    ASSERT_NE(utfChars, nullptr);
    EXPECT_EQ(isCopy, JNI_FALSE);
    EXPECT_STREQ(utfChars, "Inotia4-\xE9\xB8\xBF\xE8\x92\x99");
    env->functions->ReleaseStringUTFChars(env, s, utfChars);

    char subBuf[16]{};
    env->functions->GetStringUTFRegion(env, s, 0, 7, subBuf);
    EXPECT_STREQ(subBuf, "Inotia4");

    const jchar utf16Chars[] = {u'H', u'o', u'S'};
    jstring s16 = env->functions->NewString(env, utf16Chars, 3);
    ASSERT_NE(s16, nullptr);
    EXPECT_EQ(rt.GetStringUtf8(s16), "HoS");
    EXPECT_EQ(env->functions->GetStringLength(env, s16), 3);

    env->functions->DeleteLocalRef(env, s);
    env->functions->DeleteLocalRef(env, s16);
    EXPECT_EQ(rt.ActiveLocalRefCount(), 0u);
}

TEST(JniBridgeFakeObjectsTest, FileDescriptorAndDirectByteBufferAndArrays) {
    JniRuntime rt;
    auto* env = rt.Env();

    // FileDescriptor
    jobject fdObj = rt.CreateFakeFileDescriptor(42, 128, 4096);
    ASSERT_NE(fdObj, nullptr);
    EXPECT_EQ(rt.GetFileDescriptorFd(fdObj), 42);
    jclass fdClass = env->functions->GetObjectClass(env, fdObj);
    ASSERT_NE(fdClass, nullptr);
    jfieldID fdField = env->functions->GetFieldID(env, fdClass, "descriptor", "I");
    ASSERT_NE(fdField, nullptr);
    EXPECT_EQ(env->functions->GetIntField(env, fdObj, fdField), 42);
    env->functions->SetIntField(env, fdObj, fdField, 77);
    EXPECT_EQ(rt.GetFileDescriptorFd(fdObj), 77);

    // DirectByteBuffer (external + owned, matching CEventHandler 16B & 2048B buffers)
    uint8_t externalBuf[64]{};
    jobject extBb = env->functions->NewDirectByteBuffer(env, externalBuf, sizeof(externalBuf));
    ASSERT_NE(extBb, nullptr);
    EXPECT_EQ(env->functions->GetDirectBufferAddress(env, extBb), externalBuf);
    EXPECT_EQ(env->functions->GetDirectBufferCapacity(env, extBb), 64);

    jobject ringBb = rt.CreateOwnedDirectByteBuffer(2048);
    ASSERT_NE(ringBb, nullptr);
    EXPECT_NE(env->functions->GetDirectBufferAddress(env, ringBb), nullptr);
    EXPECT_EQ(env->functions->GetDirectBufferCapacity(env, ringBb), 2048);

    // Primitive & object arrays
    jintArray iArr = env->functions->NewIntArray(env, 4);
    ASSERT_NE(iArr, nullptr);
    EXPECT_EQ(env->functions->GetArrayLength(env, iArr), 4);
    const jint initInts[4] = {10, 20, 30, 40};
    env->functions->SetIntArrayRegion(env, iArr, 0, 4, initInts);
    jint* rawInts = env->functions->GetIntArrayElements(env, iArr, nullptr);
    ASSERT_NE(rawInts, nullptr);
    EXPECT_EQ(rawInts[2], 30);
    rawInts[2] = 99;
    env->functions->ReleaseIntArrayElements(env, iArr, rawInts, 0);
    jint readBack[2]{};
    env->functions->GetIntArrayRegion(env, iArr, 2, 2, readBack);
    EXPECT_EQ(readBack[0], 99);
    EXPECT_EQ(readBack[1], 40);

    jfloatArray fArr = env->functions->NewFloatArray(env, 3);
    jfloat* rawFloats = env->functions->GetFloatArrayElements(env, fArr, nullptr);
    ASSERT_NE(rawFloats, nullptr);
    rawFloats[0] = 1.5f;
    env->functions->ReleaseFloatArrayElements(env, fArr, rawFloats, 0);

    jclass strCls = env->functions->FindClass(env, "java/lang/String");
    jstring elem0 = env->functions->NewStringUTF(env, "alpha");
    jobjectArray objArr = env->functions->NewObjectArray(env, 2, strCls, elem0);
    ASSERT_NE(objArr, nullptr);
    jobject fetched = env->functions->GetObjectArrayElement(env, objArr, 1);
    EXPECT_EQ(env->functions->IsSameObject(env, elem0, fetched), JNI_TRUE);

    EXPECT_EQ(env->functions->PopLocalFrame(env, nullptr), nullptr);
    EXPECT_EQ(rt.ActiveLocalRefCount(), 0u);
}

TEST(JniBridgeRefsAndExceptionsTest, ReferenceLifecyclesAndFramesAndExceptions) {
    JniRuntime rt;
    auto* env = rt.Env();

    ASSERT_EQ(env->functions->PushLocalFrame(env, 8), JNI_OK);
    jclass clsLocal = env->functions->FindClass(env, "com/com2us/wrapper/common/CCommonAPI");
    ASSERT_NE(clsLocal, nullptr);
    EXPECT_EQ(env->functions->GetObjectRefType(env, clsLocal), JNILocalRefType);

    jobject clsGlobal = env->functions->NewGlobalRef(env, clsLocal);
    ASSERT_NE(clsGlobal, nullptr);
    EXPECT_EQ(env->functions->GetObjectRefType(env, clsGlobal), JNIGlobalRefType);
    EXPECT_EQ(env->functions->IsSameObject(env, clsLocal, clsGlobal), JNI_TRUE);

    jweak clsWeak = env->functions->NewWeakGlobalRef(env, clsLocal);
    ASSERT_NE(clsWeak, nullptr);
    EXPECT_EQ(env->functions->GetObjectRefType(env, clsWeak), JNIWeakGlobalRefType);

    jstring kept = env->functions->NewStringUTF(env, "survives-pop");
    jobject popped = env->functions->PopLocalFrame(env, kept);
    ASSERT_NE(popped, nullptr);
    EXPECT_EQ(rt.GetStringUtf8(reinterpret_cast<jstring>(popped)), "survives-pop");
    EXPECT_EQ(rt.ActiveLocalRefCount(), 1u);
    EXPECT_EQ(rt.ActiveGlobalRefCount(), 1u);
    EXPECT_EQ(rt.ActiveWeakGlobalRefCount(), 1u);

    env->functions->DeleteLocalRef(env, popped);
    env->functions->DeleteGlobalRef(env, clsGlobal);
    env->functions->DeleteWeakGlobalRef(env, clsWeak);
    EXPECT_EQ(rt.ActiveLocalRefCount(), 0u);
    EXPECT_EQ(rt.ActiveGlobalRefCount(), 0u);
    EXPECT_EQ(rt.ActiveWeakGlobalRefCount(), 0u);

    // Exceptions
    EXPECT_EQ(env->functions->ExceptionCheck(env), JNI_FALSE);
    jclass objCls = env->functions->FindClass(env, "java/lang/Object");
    EXPECT_EQ(env->functions->ThrowNew(env, objCls, "test failure"), JNI_OK);
    EXPECT_EQ(env->functions->ExceptionCheck(env), JNI_TRUE);
    jthrowable ex = env->functions->ExceptionOccurred(env);
    EXPECT_NE(ex, nullptr);
    env->functions->ExceptionClear(env);
    EXPECT_EQ(env->functions->ExceptionCheck(env), JNI_FALSE);
    env->functions->DeleteLocalRef(env, ex);
    env->functions->DeleteLocalRef(env, objCls);
}

TEST(JniBridgeDispatchTest, UnimplementedCallsDegradeSafelyAndLogClassMethodSig) {
    JniRuntime rt;
    std::vector<std::string> logs;
    rt.SetLogCallback([&](JniLogLevel, std::string_view msg) {
        logs.emplace_back(msg);
    });
    auto* env = rt.Env();

    // Unknown FindClass logs class name and returns nullptr cleanly.
    EXPECT_EQ(env->functions->FindClass(env, "com/unknown/MissingClass"), nullptr);
    ASSERT_FALSE(logs.empty());
    EXPECT_NE(logs.back().find("com/unknown/MissingClass"), std::string::npos);

    // Unimplemented GetStaticMethodID + CallStaticIntMethod must NOT crash and must log all 3 parts.
    logs.clear();
    jclass fnCls = env->functions->FindClass(env, "com/com2us/wrapper/function/CFunction");
    ASSERT_NE(fnCls, nullptr);
    jmethodID mid = env->functions->GetStaticMethodID(env, fnCls, "unknownHelper", "(ILjava/lang/String;)I");
    ASSERT_NE(mid, nullptr);
    EXPECT_GE(logs.size(), 1u);
    EXPECT_NE(logs.back().find("com/com2us/wrapper/function/CFunction"), std::string::npos);
    EXPECT_NE(logs.back().find("unknownHelper"), std::string::npos);
    EXPECT_NE(logs.back().find("(ILjava/lang/String;)I"), std::string::npos);

    jstring arg = env->functions->NewStringUTF(env, "hello");
    const jint result = env->functions->CallStaticIntMethod(env, fnCls, mid, 7, arg);
    EXPECT_EQ(result, 0);
    ASSERT_GE(logs.size(), 2u);
    EXPECT_NE(logs.back().find("CFunction"), std::string::npos);
    EXPECT_NE(logs.back().find("unknownHelper"), std::string::npos);
    EXPECT_NE(logs.back().find("(ILjava/lang/String;)I"), std::string::npos);

    jmethodID strMid = env->functions->GetStaticMethodID(env, fnCls, "unknownStr", "()Ljava/lang/String;");
    EXPECT_EQ(env->functions->CallStaticObjectMethod(env, fnCls, strMid), nullptr);

    // Even null jmethodID / null jclass must not crash.
    EXPECT_EQ(env->functions->GetMethodID(env, nullptr, "foo", "()V"), nullptr);
    EXPECT_EQ(env->functions->CallIntMethod(env, nullptr, nullptr), 0);
    env->functions->CallVoidMethod(env, nullptr, nullptr);

    // Registered custom handler + ModuleManager$SERVER_STATE offline static field
    rt.RegisterMethodHandler(
        "com/com2us/wrapper/function/CResource",
        "getFileSize",
        "(Ljava/lang/String;)I",
        true,
        [](JniRuntime& runtime, jobject, const std::vector<jvalue>& args) {
            jvalue out{};
            const std::string path = runtime.GetStringUtf8(reinterpret_cast<jstring>(args[0].l));
            out.i = path == "appinfo.dat" ? 512 : -1;
            return out;
        });
    jclass resCls = env->functions->FindClass(env, "com/com2us/wrapper/function/CResource");
    jmethodID getSizeMid = env->functions->GetStaticMethodID(env, resCls, "getFileSize", "(Ljava/lang/String;)I");
    jstring pathStr = env->functions->NewStringUTF(env, "appinfo.dat");
    EXPECT_EQ(env->functions->CallStaticIntMethod(env, resCls, getSizeMid, pathStr), 512);

    // Late RegisterMethodHandler must update in place so previously issued jmethodID remains valid.
    jmethodID deferredMid = env->functions->GetStaticMethodID(env, resCls, "deferredOp", "()I");
    ASSERT_NE(deferredMid, nullptr);
    EXPECT_EQ(env->functions->CallStaticIntMethod(env, resCls, deferredMid), 0);
    rt.RegisterMethodHandler(
        "com/com2us/wrapper/function/CResource",
        "deferredOp",
        "()I",
        true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) {
            jvalue out{};
            out.i = 123;
            return out;
        });
    EXPECT_EQ(env->functions->GetStaticMethodID(env, resCls, "deferredOp", "()I"), deferredMid);
    EXPECT_EQ(env->functions->CallStaticIntMethod(env, resCls, deferredMid), 123);

    // Late RegisterStaticFieldDefault must also update in place without dangling jfieldID.
    jfieldID deferredFid = env->functions->GetStaticFieldID(env, resCls, "apiLevel", "I");
    ASSERT_NE(deferredFid, nullptr);
    EXPECT_EQ(env->functions->GetStaticIntField(env, resCls, deferredFid), 0);
    jvalue apiVal{};
    apiVal.i = 20;
    rt.RegisterStaticFieldDefault("com/com2us/wrapper/function/CResource", "apiLevel", "I", apiVal);
    EXPECT_EQ(env->functions->GetStaticFieldID(env, resCls, "apiLevel", "I"), deferredFid);
    EXPECT_EQ(env->functions->GetStaticIntField(env, resCls, deferredFid), 20);

    jclass stateCls = env->functions->FindClass(env, "com/com2us/module/manager/ModuleManager$SERVER_STATE");
    jfieldID offlineFid = env->functions->GetStaticFieldID(
        env, stateCls, "OFFLINE", "Lcom/com2us/module/manager/ModuleManager$SERVER_STATE;");
    jobject offlineObj = env->functions->GetStaticObjectField(env, stateCls, offlineFid);
    ASSERT_NE(offlineObj, nullptr);
    jmethodID nameMid = env->functions->GetMethodID(env, stateCls, "name", "()Ljava/lang/String;");
    jstring stateName = reinterpret_cast<jstring>(env->functions->CallObjectMethod(env, offlineObj, nameMid));
    EXPECT_EQ(rt.GetStringUtf8(stateName), "OFFLINE");

    env->functions->PopLocalFrame(env, nullptr);
}

namespace {

struct MockCallTracker {
    int jniOnLoadCalls = 0;
    int useFmodCalls = 0;
    int setClassCalls = 0;
    std::string lastInitClass;
    std::string lastFinalizeClass;
    int tzOffset = -1;
    int screenArgs[6]{};
    int kernelProcessCalls = 0;
    int safeInsets[4]{};
    int reapplySize[2]{};
    int directBufCapacity = -1;
    int textInputArgs[2]{};
    int userInputLen = -1;
};

MockCallTracker g_tracker;

jint MockJniOnLoad(JavaVM* vm, void*) {
    void* env = nullptr;
    if (vm != nullptr && vm->functions->GetEnv(vm, &env, JNI_VERSION_1_6) == JNI_OK) {
        ++g_tracker.jniOnLoadCalls;
        return JNI_VERSION_1_6;
    }
    return JNI_ERR;
}
jint MockUseFmod(JNIEnv*, jobject) { ++g_tracker.useFmodCalls; return 0; }
void MockSetClass(JNIEnv*, jclass) { ++g_tracker.setClassCalls; }
void MockInit(JNIEnv* env, jobject, jstring s) {
    const char* p = env->functions->GetStringUTFChars(env, s, nullptr);
    g_tracker.lastInitClass = p != nullptr ? p : "";
    env->functions->ReleaseStringUTFChars(env, s, p);
}
void MockFinalize(JNIEnv* env, jobject, jstring s) {
    const char* p = env->functions->GetStringUTFChars(env, s, nullptr);
    g_tracker.lastFinalizeClass = p != nullptr ? p : "";
    env->functions->ReleaseStringUTFChars(env, s, p);
}
void MockDataInit(JNIEnv*, jobject, jint tz) { g_tracker.tzOffset = tz; }
void MockSetScreenSize(JNIEnv*, jobject, jint a, jint b, jint c, jint d, jint e, jint f) {
    g_tracker.screenArgs[0] = a; g_tracker.screenArgs[1] = b; g_tracker.screenArgs[2] = c;
    g_tracker.screenArgs[3] = d; g_tracker.screenArgs[4] = e; g_tracker.screenArgs[5] = f;
}
void MockVoidObj(JNIEnv*, jobject) {}
void MockVoidCls(JNIEnv*, jclass) {}
void MockFontInit(JNIEnv*, jobject, jintArray, jint, jint, jint) {}
void MockEventInit(JNIEnv* env, jobject, jobject, jobject ringBuf, jint, jint) {
    g_tracker.directBufCapacity = static_cast<int>(env->functions->GetDirectBufferCapacity(env, ringBuf));
}
void MockSensorInit(JNIEnv*, jobject, jfloatArray) {}
void MockKernelProcess(JNIEnv*, jclass) { ++g_tracker.kernelProcessCalls; }
void MockReapplyScreenSize(JNIEnv*, jclass, jint w, jint h) {
    g_tracker.reapplySize[0] = w; g_tracker.reapplySize[1] = h;
}
void MockSetSafeInsets(JNIEnv*, jclass, jint l, jint t, jint r, jint b) {
    g_tracker.safeInsets[0] = l; g_tracker.safeInsets[1] = t;
    g_tracker.safeInsets[2] = r; g_tracker.safeInsets[3] = b;
}
void MockTextInputCB(JNIEnv*, jobject, jint a, jint b) {
    g_tracker.textInputArgs[0] = a; g_tracker.textInputArgs[1] = b;
}
void MockUserInputCB(JNIEnv* env, jobject, jbyteArray arr) {
    g_tracker.userInputLen = env->functions->GetArrayLength(env, arr);
}

} // namespace

TEST(JniBridgeEntrypointsTest, BindsAll31CoreWrappersAndBypasses34SdkEntries) {
    g_tracker = MockCallTracker{};
    std::unordered_map<std::string, void*> symTable = {
        {"JNI_OnLoad", reinterpret_cast<void*>(&MockJniOnLoad)},
        {"Java_com_com2us_inotia4_normal_freefull_google_global_android_common_MainActivity_nativeUseFmod", reinterpret_cast<void*>(&MockUseFmod)},
        {"Java_com_com2us_wrapper_kernel_CWrapper_nativeSetClass", reinterpret_cast<void*>(&MockSetClass)},
        {"Java_com_com2us_wrapper_kernel_CWrapper_nativeInitialize", reinterpret_cast<void*>(&MockInit)},
        {"Java_com_com2us_wrapper_kernel_CWrapper_nativeFinalize", reinterpret_cast<void*>(&MockFinalize)},
        {"Java_com_com2us_wrapper_kernel_CWrapperData_nativeInitialize", reinterpret_cast<void*>(&MockDataInit)},
        {"Java_com_com2us_wrapper_kernel_CWrapperData_nativeSetScreenSize", reinterpret_cast<void*>(&MockSetScreenSize)},
        {"Java_com_com2us_wrapper_kernel_CWrapperData_nativeFinalize", reinterpret_cast<void*>(&MockVoidObj)},
        {"Java_com_com2us_wrapper_common_CCommonAPI_nativeInitialize", reinterpret_cast<void*>(&MockVoidCls)},
        {"Java_com_com2us_wrapper_common_CCommonAPI_nativeUninitialize", reinterpret_cast<void*>(&MockVoidCls)},
        {"Java_com_com2us_wrapper_font_CFont_nativeFontInitialize", reinterpret_cast<void*>(&MockFontInit)},
        {"Java_com_com2us_wrapper_kernel_CEventHandler_nativeEventHandlerInitialize", reinterpret_cast<void*>(&MockEventInit)},
        {"Java_com_com2us_wrapper_kernel_CEventHandler_nativeRemoveAll", reinterpret_cast<void*>(&MockVoidObj)},
        {"Java_com_com2us_wrapper_sensor_CSensor_nativeSensorInitialize", reinterpret_cast<void*>(&MockSensorInit)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeStart", reinterpret_cast<void*>(&MockVoidCls)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeStartClet", reinterpret_cast<void*>(&MockVoidCls)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeProcess", reinterpret_cast<void*>(&MockKernelProcess)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeCheckQueueEvent", reinterpret_cast<void*>(&MockVoidCls)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeOnScreenSizeChanged", reinterpret_cast<void*>(&MockVoidCls)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeReapplyScreenSize", reinterpret_cast<void*>(&MockReapplyScreenSize)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeSetSafeInsets", reinterpret_cast<void*>(&MockSetSafeInsets)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeSurfaceRecreated", reinterpret_cast<void*>(&MockVoidCls)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativePause", reinterpret_cast<void*>(&MockVoidCls)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativePauseClet", reinterpret_cast<void*>(&MockVoidCls)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeResume", reinterpret_cast<void*>(&MockVoidCls)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeResumeClet", reinterpret_cast<void*>(&MockVoidCls)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeDestroy", reinterpret_cast<void*>(&MockVoidCls)},
        {"Java_com_com2us_wrapper_kernel_CWrapperKernel_nativeDestroyClet", reinterpret_cast<void*>(&MockVoidCls)},
        {"Java_com_com2us_wrapper_WrapperUserDefined_nativeExitCB", reinterpret_cast<void*>(&MockVoidCls)},
        {"Java_com_com2us_wrapper_ui_CTextInput_nativeCallback", reinterpret_cast<void*>(&MockTextInputCB)},
        {"Java_com_com2us_wrapper_ui_CUserInput_nativeCallback", reinterpret_cast<void*>(&MockUserInputCB)},
    };

    GameJniEntrypoints entries;
    EXPECT_EQ(entries.Bind([&](std::string_view name) -> void* {
        auto it = symTable.find(std::string(name));
        return it != symTable.end() ? it->second : nullptr;
    }), 31u);
    EXPECT_EQ(entries.BoundCoreCount(), 31u);

    JniRuntime rt;
    auto* env = rt.Env();

    EXPECT_EQ(entries.JniOnLoad(rt), JNI_VERSION_1_6);
    EXPECT_EQ(g_tracker.jniOnLoadCalls, 1);
    EXPECT_EQ(entries.MainActivityNativeUseFmod(rt), 0);
    EXPECT_EQ(g_tracker.useFmodCalls, 1);
    entries.CWrapperNativeSetClass(rt);
    EXPECT_EQ(g_tracker.setClassCalls, 1);
    entries.CWrapperNativeInitialize(rt, "com.com2us.wrapper.game.CGameManager");
    EXPECT_EQ(g_tracker.lastInitClass, "com.com2us.wrapper.game.CGameManager");
    entries.CWrapperDataNativeInitialize(rt, 28800000);
    EXPECT_EQ(g_tracker.tzOffset, 28800000);
    entries.CWrapperDataNativeSetScreenSize(rt, 1280, 720, 0, 0, 1280, 720);
    EXPECT_EQ(g_tracker.screenArgs[0], 1280);
    EXPECT_EQ(g_tracker.screenArgs[1], 720);
    entries.CCommonApiNativeInitialize(rt);

    jintArray fontBuf = env->functions->NewIntArray(env, 16);
    entries.CFontNativeFontInitialize(rt, fontBuf, 4, 4, 0);
    jobject metaBuf = rt.CreateOwnedDirectByteBuffer(16);
    jobject ringBuf = rt.CreateOwnedDirectByteBuffer(2048);
    entries.CEventHandlerNativeEventHandlerInitialize(rt, metaBuf, ringBuf, 256, 8);
    EXPECT_EQ(g_tracker.directBufCapacity, 2048);
    jfloatArray sensorArr = env->functions->NewFloatArray(env, 3);
    entries.CSensorNativeSensorInitialize(rt, sensorArr);

    entries.CWrapperKernelNativeSetSafeInsets(rt, 10, 20, 30, 40);
    EXPECT_EQ(g_tracker.safeInsets[2], 30);
    entries.CWrapperKernelNativeReapplyScreenSize(rt, 1920, 1080);
    EXPECT_EQ(g_tracker.reapplySize[1], 1080);
    entries.CWrapperKernelNativeStart(rt);
    entries.CWrapperKernelNativeStartClet(rt);
    entries.CWrapperKernelNativeProcess(rt);
    EXPECT_EQ(g_tracker.kernelProcessCalls, 1);
    entries.CWrapperKernelNativeCheckQueueEvent(rt);
    entries.CWrapperKernelNativeOnScreenSizeChanged(rt);
    entries.CWrapperKernelNativeSurfaceRecreated(rt);
    entries.CWrapperKernelNativePause(rt);
    entries.CWrapperKernelNativePauseClet(rt);
    entries.CWrapperKernelNativeResume(rt);
    entries.CWrapperKernelNativeResumeClet(rt);
    entries.CWrapperKernelNativeDestroyClet(rt);
    entries.CWrapperKernelNativeDestroy(rt);

    entries.WrapperUserDefinedNativeExitCB(rt);
    entries.CTextInputNativeCallback(rt, 1, 2);
    EXPECT_EQ(g_tracker.textInputArgs[1], 2);
    jbyteArray inputBytes = env->functions->NewByteArray(env, 5);
    entries.CUserInputNativeCallback(rt, inputBytes);
    EXPECT_EQ(g_tracker.userInputLen, 5);
    entries.CEventHandlerNativeRemoveAll(rt);
    entries.CCommonApiNativeUninitialize(rt);
    entries.CWrapperDataNativeFinalize(rt);
    entries.CWrapperNativeFinalize(rt, "com.com2us.wrapper.game.CGameManager");
    EXPECT_EQ(g_tracker.lastFinalizeClass, "com.com2us.wrapper.game.CGameManager");

    env->functions->DeleteLocalRef(env, fontBuf);
    env->functions->DeleteLocalRef(env, metaBuf);
    env->functions->DeleteLocalRef(env, ringBuf);
    env->functions->DeleteLocalRef(env, sensorArr);
    env->functions->DeleteLocalRef(env, inputBytes);
    EXPECT_EQ(rt.ActiveLocalRefCount(), 0u);

    // Offline bypass verification for all 34 SDK entries (respecting BypassPolicy)
    std::vector<std::string> bypassLogs;
    rt.SetLogCallback([&](JniLogLevel, std::string_view msg) { bypassLogs.emplace_back(msg); });

    size_t bypassCount = 0;
    const auto* bypass = GetSdkBypassEntries(&bypassCount);
    for (size_t i = 0; i < bypassCount; ++i) {
        jboolean boolOut = JNI_TRUE;
        jint intOut = -1;
        EXPECT_TRUE(GameJniEntrypoints::BypassSdkEntry(rt, bypass[i].symbolName, &boolOut, &intOut));
        if (bypass[i].bypassPolicy == BypassPolicy::kReturnFalse ||
            bypass[i].bypassPolicy == BypassPolicy::kIgnoreCallback) {
            EXPECT_EQ(boolOut, JNI_FALSE);
        }
        if (bypass[i].bypassPolicy == BypassPolicy::kReturnZero ||
            bypass[i].bypassPolicy == BypassPolicy::kIgnoreCallback) {
            EXPECT_EQ(intOut, 0);
        }
    }
    EXPECT_FALSE(GameJniEntrypoints::BypassSdkEntry(rt, "JNI_OnLoad"));

    jboolean skipBool = JNI_TRUE;
    jint skipInt = 42;
    EXPECT_TRUE(GameJniEntrypoints::BypassSdkEntry(
        rt,
        "Java_com_com2us_inotia4_normal_freefull_google_global_android_common_MainActivity_nativeHerculesInit",
        &skipBool,
        &skipInt));
    EXPECT_NE(bypassLogs.back().find("policy=skip_call"), std::string::npos);

    jboolean httpBool = JNI_TRUE;
    EXPECT_TRUE(GameJniEntrypoints::BypassSdkEntry(
        rt,
        "Java_com_com2us_wrapper_network_CWrapperHttp_nativeIsExistConnectingCB",
        &httpBool,
        nullptr));
    EXPECT_EQ(httpBool, JNI_FALSE);
    EXPECT_NE(bypassLogs.back().find("policy=return_false"), std::string::npos);
}

namespace {

int32_t g_activeUserCallbackCalls = 0;
int32_t g_activeUserLastCode = -1;

void MockActiveUserNotifierCb(int32_t code) {
    ++g_activeUserCallbackCalls;
    g_activeUserLastCode = code;
}

void MockJavaActiveUserNotifier(JNIEnv*, jclass, jlong fnPtr, jint code) {
    auto fn = reinterpret_cast<void (*)(int32_t)>(static_cast<uintptr_t>(fnPtr));
    if (fn != nullptr) {
        fn(code);
    }
}

struct MockMarketListCbRecord {
    int calls = 0;
    jlong cbPtr = 0;
    jint errType = 0;
    jint errCode = 0;
    bool errMsgNonNull = false;
    std::string errMsg;
    jobject marketList = reinterpret_cast<jobject>(0x1);
};

MockMarketListCbRecord g_marketListCb;

void MockJavaInAppV4CsMarketListCB(
    JNIEnv* env,
    jclass,
    jlong cbPtr,
    jint errType,
    jint errCode,
    jstring errMsg,
    jobject marketList) {
    ++g_marketListCb.calls;
    g_marketListCb.cbPtr = cbPtr;
    g_marketListCb.errType = errType;
    g_marketListCb.errCode = errCode;
    g_marketListCb.errMsgNonNull = (errMsg != nullptr);
    if (env != nullptr && errMsg != nullptr) {
        const char* chars = env->functions->GetStringUTFChars(env, errMsg, nullptr);
        if (chars != nullptr) {
            g_marketListCb.errMsg = chars;
            env->functions->ReleaseStringUTFChars(env, errMsg, chars);
        }
    }
    g_marketListCb.marketList = marketList;
}

} // namespace

TEST(CryptoHashTest, ComputesMd5Sha1Sha256StandardVectorsAndRejectsUnknown) {
    const uint8_t abc[] = {'a', 'b', 'c'};

    EXPECT_EQ(ComputeHashHex("MD5", abc, sizeof(abc)), "900150983cd24fb0d6963f7d28e17f72");
    EXPECT_EQ(ComputeHashHex("sha-1", abc, sizeof(abc)), "a9993e364706816aba3e25717850c26c9cd0d89d");
    EXPECT_EQ(
        ComputeHashHex("SHA-256", abc, sizeof(abc)),
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    EXPECT_EQ(ComputeHash("SHA256", nullptr, 0).size(), 32u);
    EXPECT_TRUE(ComputeHash("CRC32", abc, sizeof(abc)).empty());
}

TEST(AppPropertyStoreTest, PersistsGetSetRemoveAcrossInstances) {
    namespace fs = std::filesystem;
    const fs::path propFile = fs::temp_directory_path() / "inotia4_test_app_props.bin";
    std::error_code ec;
    fs::remove(propFile, ec);

    const std::vector<uint8_t> key = {'S', 'A', 'V', 'E', '_', 'K', 'E', 'Y'};
    const std::vector<uint8_t> val = {0x01, 0x02, 0x03, 0xFF};

    {
        AppPropertyStore store(propFile.generic_string());
        EXPECT_FALSE(store.Get(key).has_value());
        store.Set(key, val);
        ASSERT_TRUE(store.Get(key).has_value());
        EXPECT_EQ(*store.Get(key), val);
    }

    {
        AppPropertyStore reloaded(propFile.generic_string());
        ASSERT_TRUE(reloaded.Get(key).has_value());
        EXPECT_EQ(*reloaded.Get(key), val);
        reloaded.Remove(key);
        EXPECT_EQ(reloaded.Size(), 0u);
    }

    {
        AppPropertyStore afterRemove(propFile.generic_string());
        EXPECT_FALSE(afterRemove.Get(key).has_value());
    }

    fs::remove(propFile, ec);
}

TEST(BitmapFontRendererTest, MeasuresAndRasterizesSingleLineAndWrappedRect) {
    EXPECT_GE(BitmapFontRenderer::LineHeight(20), 20);
    const int32_t w = BitmapFontRenderer::MeasureWidth("Inotia 4", 16);
    EXPECT_GT(w, 0);

    std::vector<int32_t> pixels(static_cast<size_t>(256 * 64), 0);
    int32_t outH = 0;
    const int32_t drawnW = BitmapFontRenderer::RenderText("OK", 16, pixels.data(), 256, 64, &outH);
    EXPECT_GT(drawnW, 0);
    EXPECT_LE(drawnW, 256);
    EXPECT_GT(outH, 0);

    // Byte 3 of rasterized glyph pixels holds alpha coverage (> 0 for lit pixels).
    bool hasLitPixel = false;
    for (int32_t row = 0; row < outH; ++row) {
        for (int32_t col = 0; col < drawnW; ++col) {
            const uint32_t argb = static_cast<uint32_t>(pixels[static_cast<size_t>(row * drawnW + col)]);
            if ((argb >> 24) != 0u) {
                hasLitPixel = true;
            }
        }
    }
    EXPECT_TRUE(hasLitPixel);

    int32_t rectW = 0;
    int32_t rectH = 0;
    BitmapFontRenderer::MeasureInRect("Hello World Wrap Test", 16, 48, 80, &rectW, &rectH);
    EXPECT_GT(rectW, 0);
    EXPECT_LE(rectW, 48);
    EXPECT_GT(rectH, BitmapFontRenderer::LineHeight(16));

    std::fill(pixels.begin(), pixels.end(), 0);
    const int32_t drawnRectH = BitmapFontRenderer::RenderTextInRect(
        "Center", 16, 64, 64, 2, pixels.data(), 256, 64);
    EXPECT_GT(drawnRectH, 0);
}

TEST(CFontHooksTest, DrawsAlphaBytesAndWritesDrawTextExMarker) {
    JniRuntime rt;
    JNIEnv* env = rt.Env();

    jintArray fontBuf = env->functions->NewIntArray(env, 128 * 64);
    jobject globalBuf = env->functions->NewGlobalRef(env, fontBuf);
    RegisterCFontHooks(rt, globalBuf, 128, 64);

    jclass fontCls = env->functions->FindClass(env, "com/com2us/wrapper/font/CFont");
    jmethodID widthMid = env->functions->GetMethodID(env, fontCls, "getStringWidth", "([BII)I");
    jmethodID drawExMid = env->functions->GetMethodID(env, fontCls, "drawText", "([BII[I)I");

    const char text[] = "Play";
    jbyteArray textArr = env->functions->NewByteArray(env, 4);
    env->functions->SetByteArrayRegion(env, textArr, 0, 4, reinterpret_cast<const jbyte*>(text));
    jintArray outArr = env->functions->NewIntArray(env, 4);

    EXPECT_GT(env->functions->CallIntMethod(env, nullptr, widthMid, textArr, 16, 0), 0);
    const jint width = env->functions->CallIntMethod(env, nullptr, drawExMid, textArr, 16, 2, outArr);
    EXPECT_GT(width, 0);

    jint outMarker = 0;
    env->functions->GetIntArrayRegion(env, outArr, 0, 1, &outMarker);
    EXPECT_EQ(outMarker, -1);

    env->functions->DeleteLocalRef(env, textArr);
    env->functions->DeleteLocalRef(env, outArr);
    env->functions->DeleteGlobalRef(env, globalBuf);
    env->functions->DeleteLocalRef(env, fontBuf);
}

TEST(CFontHooksTest, PacksRgbaAlphaAndRoutesInRectArgsWithCustomRasterizer) {
    // 1. Pure C++ pixel packing: RGBA/BGRA byte-3 alpha -> 0xAAFFFFFF (or 0 when alpha==0)
    const uint8_t srcRgba[4 * 3 * 2] = {
        // row 0 (width=2, srcStride=12 -> 3 pixels/row with padding pixel)
        10, 20, 30, 0x00,   100, 110, 120, 0x80,   255, 255, 255, 0xFF,
        // row 1
        50, 60, 70, 0xFF,   10, 20, 30, 0x40,      0, 0, 0, 0x00,
    };
    std::vector<int32_t> dstPixels(2 * 2, -1);
    PackRgbaAlphaToFontPixels(srcRgba, 2, 2, 12, dstPixels.data(), 2, 2);
    EXPECT_EQ(static_cast<uint32_t>(dstPixels[0]), 0x00000000u);
    EXPECT_EQ(static_cast<uint32_t>(dstPixels[1]), 0x80FFFFFFu);
    EXPECT_EQ(static_cast<uint32_t>(dstPixels[2]), 0xFFFFFFFFu);
    EXPECT_EQ(static_cast<uint32_t>(dstPixels[3]), 0x40FFFFFFu);

    // 2. Verify CSGLFont getStringWidthHeightInRect & drawTextInRect arg order + custom rasterizer
    struct RecordingRasterizer final : public IFontRasterizer {
        mutable int32_t lastRectWidth = -1;
        mutable int32_t lastRectHeight = -1;
        mutable int32_t lastAlign = -1;

        int32_t LineHeight(int32_t fontSize) const override {
            return BitmapFontRenderer::LineHeight(fontSize);
        }
        int32_t MeasureWidth(std::string_view utf8, int32_t fontSize) const override {
            return BitmapFontRenderer::MeasureWidth(utf8, fontSize);
        }
        void MeasureInRect(
            std::string_view,
            int32_t,
            int32_t rectWidth,
            int32_t rectHeight,
            int32_t* outWidth,
            int32_t* outHeight) const override {
            lastRectWidth = rectWidth;
            lastRectHeight = rectHeight;
            if (outWidth) *outWidth = 88;
            if (outHeight) *outHeight = 44;
        }
        int32_t RenderText(
            std::string_view utf8,
            int32_t fontSize,
            int32_t* pixelBuf,
            int32_t bufWidth,
            int32_t bufHeight,
            int32_t* outHeight) const override {
            return BitmapFontRenderer::RenderText(
                utf8, fontSize, pixelBuf, bufWidth, bufHeight, outHeight);
        }
        int32_t RenderTextInRect(
            std::string_view,
            int32_t,
            int32_t rectWidth,
            int32_t rectHeight,
            int32_t align,
            int32_t*,
            int32_t,
            int32_t) const override {
            lastRectWidth = rectWidth;
            lastRectHeight = rectHeight;
            lastAlign = align;
            return 44;
        }
    };

    auto recorder = std::make_shared<RecordingRasterizer>();
    JniRuntime rt;
    JNIEnv* env = rt.Env();
    jintArray fontBuf = env->functions->NewIntArray(env, 128 * 64);
    jobject globalBuf = env->functions->NewGlobalRef(env, fontBuf);
    RegisterCFontHooks(rt, globalBuf, 128, 64, recorder);

    jclass sglCls = env->functions->FindClass(env, "com/com2us/wrapper/font/CSGLFont");
    jmethodID measureRectMid = env->functions->GetMethodID(
        env, sglCls, "getStringWidthHeightInRect", "([BIIII[I)I");
    jmethodID drawRectMid = env->functions->GetMethodID(
        env, sglCls, "drawTextInRect", "([BIIIII)I");

    const char text[] = "Alert";
    jbyteArray textArr = env->functions->NewByteArray(env, 5);
    env->functions->SetByteArrayRegion(env, textArr, 0, 5, reinterpret_cast<const jbyte*>(text));
    jintArray sizeArr = env->functions->NewIntArray(env, 2);

    // Signature: (text, fontSize=18, encoding=0, rectWidth=200, lineBreakMode=1, outSize)
    const jint wRet = env->functions->CallIntMethod(
        env, nullptr, measureRectMid, textArr, 18, 0, 200, 1, sizeArr);
    EXPECT_EQ(wRet, 88);
    EXPECT_EQ(recorder->lastRectWidth, 200);
    EXPECT_EQ(recorder->lastRectHeight, 0);

    jint measured[2]{};
    env->functions->GetIntArrayRegion(env, sizeArr, 0, 2, measured);
    EXPECT_EQ(measured[0], 88);
    EXPECT_EQ(measured[1], 44);

    // Signature: (text, fontSize=18, encoding=0, align=2, rectWidth=200, lineBreakMode=1)
    const jint hRet = env->functions->CallIntMethod(
        env, nullptr, drawRectMid, textArr, 18, 0, 2, 200, 1);
    EXPECT_EQ(hRet, 44);
    EXPECT_EQ(recorder->lastAlign, 2);
    EXPECT_EQ(recorder->lastRectWidth, 200);
    EXPECT_EQ(recorder->lastRectHeight, 0);

    env->functions->DeleteLocalRef(env, textArr);
    env->functions->DeleteLocalRef(env, sizeArr);
    env->functions->DeleteGlobalRef(env, globalBuf);
    env->functions->DeleteLocalRef(env, fontBuf);
}

TEST(PlatformHooksTest, HandlesPropertiesHashesHttpFailFastAndActiveUserOffline) {
    JniRuntime rt;
    JNIEnv* env = rt.Env();

    int renderCalls = 0;
    auto props = std::make_shared<AppPropertyStore>();
    PlatformJniCallbacks callbacks{};
    callbacks.onRequestRender = [&]() { ++renderCalls; };
    callbacks.appProperties = props;
    callbacks.symbolLookup = [](std::string_view name) -> void* {
        if (name == "Java_com_com2us_module_activeuser_ActiveUser_jniActiveUserNotifier") {
            return reinterpret_cast<void*>(&MockJavaActiveUserNotifier);
        }
        return nullptr;
    };
    RegisterPlatformJniHooks(rt, callbacks);

    // requestRender (instance method on CGameManager)
    jclass gmCls = env->functions->FindClass(env, "com/com2us/wrapper/game/CGameManager");
    jmethodID reqMid = env->functions->GetMethodID(env, gmCls, "requestRender", "()V");
    env->functions->CallVoidMethod(env, nullptr, reqMid);
    EXPECT_EQ(renderCalls, 1);

    // CUtility property roundtrip (instance methods on CUtility)
    jclass utilCls = env->functions->FindClass(env, "com/com2us/wrapper/utility/CUtility");
    jmethodID setPropMid = env->functions->GetMethodID(env, utilCls, "setAppProperty", "([B[B)V");
    jmethodID getPropMid = env->functions->GetMethodID(env, utilCls, "getAppProperty", "([B)[B");
    jbyteArray keyArr = env->functions->NewByteArray(env, 2);
    const jbyte keyBytes[] = {'k', '1'};
    env->functions->SetByteArrayRegion(env, keyArr, 0, 2, keyBytes);
    jbyteArray valArr = env->functions->NewByteArray(env, 3);
    const jbyte valBytes[] = {10, 20, 30};
    env->functions->SetByteArrayRegion(env, valArr, 0, 3, valBytes);
    env->functions->CallVoidMethod(env, nullptr, setPropMid, keyArr, valArr);
    jbyteArray gotArr = reinterpret_cast<jbyteArray>(
        env->functions->CallObjectMethod(env, nullptr, getPropMid, keyArr));
    ASSERT_NE(gotArr, nullptr);
    EXPECT_EQ(env->functions->GetArrayLength(env, gotArr), 3);

    // CHttpManager offline fail-fast (-1, instance method)
    jclass httpCls = env->functions->FindClass(env, "com/com2us/wrapper/network/CHttpManager");
    jmethodID openMid = env->functions->GetMethodID(env, httpCls, "netHttpOpenEx", "(Ljava/lang/String;)I");
    jstring urlStr = env->functions->NewStringUTF(env, "https://example.com");
    EXPECT_EQ(env->functions->CallIntMethod(env, nullptr, openMid, urlStr), -1);

    // ActiveUser offline completion invokes native notifier with cancel/skip code 2
    g_activeUserCallbackCalls = 0;
    g_activeUserLastCode = -1;
    jclass auCls = env->functions->FindClass(env, "com/com2us/module/activeuser/ActiveUser");
    jmethodID setAuMid = env->functions->GetMethodID(env, auCls, "setJNIActiveUserNotifier", "(J)V");
    jmethodID startMid = env->functions->GetMethodID(
        env,
        auCls,
        "start",
        "(Lcom/com2us/module/manager/ModuleManager$SERVER_STATE;)V");
    jclass stateCls = env->functions->FindClass(env, "com/com2us/module/manager/ModuleManager$SERVER_STATE");
    jfieldID liveFid = env->functions->GetStaticFieldID(
        env, stateCls, "LIVE_SERVER", "Lcom/com2us/module/manager/ModuleManager$SERVER_STATE;");
    jobject liveObj = env->functions->GetStaticObjectField(env, stateCls, liveFid);
    ASSERT_NE(liveObj, nullptr);

    env->functions->CallVoidMethod(
        env,
        nullptr,
        setAuMid,
        static_cast<jlong>(reinterpret_cast<uintptr_t>(&MockActiveUserNotifierCb)));
    env->functions->CallVoidMethod(env, nullptr, startMid, liveObj);
    EXPECT_EQ(g_activeUserCallbackCalls, 1);
    EXPECT_EQ(g_activeUserLastCode, 2);

    // CCommonAPI.generateHash
    jclass apiCls = env->functions->FindClass(env, "com/com2us/wrapper/common/CCommonAPI");
    jmethodID hashMid = env->functions->GetStaticMethodID(
        env, apiCls, "generateHash", "([BLjava/lang/String;)[B");
    jstring md5Str = env->functions->NewStringUTF(env, "MD5");
    jbyteArray emptyArr = env->functions->NewByteArray(env, 0);
    jbyteArray md5Bytes = reinterpret_cast<jbyteArray>(
        env->functions->CallStaticObjectMethod(env, apiCls, hashMid, emptyArr, md5Str));
    ASSERT_NE(md5Bytes, nullptr);
    EXPECT_EQ(env->functions->GetArrayLength(env, md5Bytes), 16);

    env->functions->DeleteLocalRef(env, emptyArr);
    env->functions->DeleteLocalRef(env, md5Bytes);
    env->functions->DeleteLocalRef(env, md5Str);
    env->functions->DeleteLocalRef(env, urlStr);
    env->functions->DeleteLocalRef(env, gotArr);
    env->functions->DeleteLocalRef(env, valArr);
    env->functions->DeleteLocalRef(env, keyArr);
}

TEST(PlatformHooksTest, ResolvesWrapperUserDefinedXmlStringsAsUtf8ByteArrays) {
    JniRuntime rt;
    JNIEnv* env = rt.Env();

    auto xmlStore = std::make_shared<XmlStringStore>();
    const std::string sampleXml =
        "<plist version=\"1.0\"><dict>"
        "<key>Title</key><string>AppTitle</string>"
        "<key>Msg</key><array><string>EN</string><string>KO</string><string>\xE4\xB8\xAD\xE6\x96\x87</string></array>"
        "</dict></plist>";
    ASSERT_TRUE(xmlStore->LoadFromBytes(
        "hive", reinterpret_cast<const uint8_t*>(sampleXml.data()), sampleXml.size()));

    PlatformJniCallbacks callbacks{};
    callbacks.xmlStrings = xmlStore;
    RegisterPlatformJniHooks(rt, callbacks);

    jclass wudCls = env->functions->FindClass(env, "com/com2us/wrapper/WrapperUserDefined");
    jmethodID xmlMid = env->functions->GetStaticMethodID(
        env, wudCls, "GetStringFromXml", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/Object;");
    jmethodID xmlExMid = env->functions->GetStaticMethodID(
        env, wudCls, "GetStringFromXmlEx", "(Ljava/lang/String;Ljava/lang/String;I)Ljava/lang/Object;");

    jstring xmlName = env->functions->NewStringUTF(env, "hive");
    jstring titleKey = env->functions->NewStringUTF(env, "Title");
    jstring msgKey = env->functions->NewStringUTF(env, "Msg");
    jstring missingKey = env->functions->NewStringUTF(env, "Missing");

    auto readBytes = [&](jobject obj) -> std::string {
        if (obj == nullptr) return {};
        auto* arr = reinterpret_cast<jbyteArray>(obj);
        const jsize n = env->functions->GetArrayLength(env, arr);
        std::string s(static_cast<size_t>(n), '\0');
        if (n > 0) {
            env->functions->GetByteArrayRegion(env, arr, 0, n, reinterpret_cast<jbyte*>(s.data()));
        }
        return s;
    };

    jobject titleObj = env->functions->CallStaticObjectMethod(env, wudCls, xmlMid, xmlName, titleKey);
    ASSERT_NE(titleObj, nullptr);
    EXPECT_EQ(readBytes(titleObj), "AppTitle");

    jobject msgObj = env->functions->CallStaticObjectMethod(env, wudCls, xmlExMid, xmlName, msgKey, 2);
    ASSERT_NE(msgObj, nullptr);
    EXPECT_EQ(readBytes(msgObj), "\xE4\xB8\xAD\xE6\x96\x87");

    jobject missingObj = env->functions->CallStaticObjectMethod(env, wudCls, xmlExMid, xmlName, missingKey, 2);
    EXPECT_EQ(missingObj, nullptr);

    env->functions->DeleteLocalRef(env, msgObj);
    env->functions->DeleteLocalRef(env, titleObj);
    env->functions->DeleteLocalRef(env, missingKey);
    env->functions->DeleteLocalRef(env, msgKey);
    env->functions->DeleteLocalRef(env, titleKey);
    env->functions->DeleteLocalRef(env, xmlName);
}

namespace {

void AppendLe16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}

void AppendLe32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

std::vector<uint8_t> BuildSyntheticAxmlPlist(
    const std::vector<std::string>& strings,
    const std::vector<std::pair<int, int>>& events) {
    // events: (kind: 0=startTag, 1=endTag, 2=text; arg=stringIndex)
    // Build UTF-8 ResStringPool chunk.
    std::vector<uint8_t> poolData;
    std::vector<uint32_t> offsets;
    for (const auto& s : strings) {
        offsets.push_back(static_cast<uint32_t>(poolData.size()));
        poolData.push_back(static_cast<uint8_t>(s.size() & 0x7F));
        poolData.push_back(static_cast<uint8_t>(s.size() & 0x7F));
        poolData.insert(poolData.end(), s.begin(), s.end());
        poolData.push_back(0);
    }
    while ((poolData.size() % 4) != 0) {
        poolData.push_back(0);
    }

    const uint32_t headerSize = 28;
    const uint32_t stringsStart = headerSize + static_cast<uint32_t>(strings.size() * 4);
    const uint32_t poolChunkSize = stringsStart + static_cast<uint32_t>(poolData.size());

    std::vector<uint8_t> body;
    // String pool chunk
    AppendLe16(body, 0x0001);
    AppendLe16(body, static_cast<uint16_t>(headerSize));
    AppendLe32(body, poolChunkSize);
    AppendLe32(body, static_cast<uint32_t>(strings.size()));
    AppendLe32(body, 0);
    AppendLe32(body, 1u << 8); // UTF8_FLAG
    AppendLe32(body, stringsStart);
    AppendLe32(body, 0);
    for (uint32_t off : offsets) {
        AppendLe32(body, off);
    }
    body.insert(body.end(), poolData.begin(), poolData.end());

    // XML node chunks
    for (const auto& ev : events) {
        if (ev.first == 0) { // START_ELEMENT (36 bytes)
            AppendLe16(body, 0x0102);
            AppendLe16(body, 16);
            AppendLe32(body, 36);
            AppendLe32(body, 1); // line
            AppendLe32(body, 0xFFFFFFFFu); // comment
            AppendLe32(body, 0xFFFFFFFFu); // ns
            AppendLe32(body, static_cast<uint32_t>(ev.second)); // name
            AppendLe16(body, 20); // attributeStart
            AppendLe16(body, 20); // attributeSize
            AppendLe16(body, 0);  // attributeCount
            AppendLe16(body, 0);
            AppendLe16(body, 0);
            AppendLe16(body, 0);
        } else if (ev.first == 1) { // END_ELEMENT (24 bytes)
            AppendLe16(body, 0x0103);
            AppendLe16(body, 16);
            AppendLe32(body, 24);
            AppendLe32(body, 1);
            AppendLe32(body, 0xFFFFFFFFu);
            AppendLe32(body, 0xFFFFFFFFu);
            AppendLe32(body, static_cast<uint32_t>(ev.second));
        } else { // CDATA / TEXT (28 bytes)
            AppendLe16(body, 0x0104);
            AppendLe16(body, 16);
            AppendLe32(body, 28);
            AppendLe32(body, 1);
            AppendLe32(body, 0xFFFFFFFFu);
            AppendLe32(body, static_cast<uint32_t>(ev.second));
            AppendLe32(body, 8);
            AppendLe32(body, 0);
        }
    }

    std::vector<uint8_t> axml;
    AppendLe16(axml, 0x0003); // RES_XML_TYPE
    AppendLe16(axml, 8);
    AppendLe32(axml, static_cast<uint32_t>(8 + body.size()));
    axml.insert(axml.end(), body.begin(), body.end());
    return axml;
}

} // namespace

TEST(XmlStringStoreTest, ParsesTextPlistAndBinaryAxmlWithLangFallback) {
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::temp_directory_path() / "inotia4_xml_store_test";
    std::error_code ec;
    fs::remove_all(tempDir, ec);
    fs::create_directories(tempDir, ec);

    // 1. Plain-text plist with single string + localized array + XML entity decoding
    const std::string textPlist =
        "<plist version=\"1.0\">\n"
        "  <dict>\n"
        "    <key>Version</key>\n"
        "    <string>1.0.2</string>\n"
        "    <key>Count</key>\n"
        "    <integer>42</integer>\n"
        "    <key>Greeting</key>\n"
        "    <array>\n"
        "      <string>Hello &amp; Play</string>\n"
        "      <string><![CDATA[A>B]]></string>\n"
        "      <string>\xE4\xBD\xA0\xE5\xA5\xBD\xE5\x86\x92\xE9\x99\xA9\xE8\x80\x85</string>\n"
        "    </array>\n"
        "  </dict>\n"
        "</plist>\n";
    {
        std::ofstream ofs(tempDir / "sample_text.xml", std::ios::binary);
        ofs.write(textPlist.data(), static_cast<std::streamsize>(textPlist.size()));
    }

    // 2. Compiled Android Binary XML (AXML) plist loaded from disk
    const std::vector<std::string> pool = {
        "plist", "dict", "key", "array", "string", "Prompt", "EN_MSG", "KO_MSG", "ZH_MSG"
    };
    const std::vector<std::pair<int, int>> events = {
        {0, 0}, {0, 1},
        {0, 2}, {2, 5}, {1, 2},
        {0, 3},
        {0, 4}, {2, 6}, {1, 4},
        {0, 4}, {2, 7}, {1, 4},
        {0, 4}, {2, 8}, {1, 4},
        {1, 3},
        {1, 1}, {1, 0},
    };
    const auto axmlBytes = BuildSyntheticAxmlPlist(pool, events);
    {
        std::ofstream ofs(tempDir / "sample_axml.xml", std::ios::binary);
        ofs.write(reinterpret_cast<const char*>(axmlBytes.data()),
                  static_cast<std::streamsize>(axmlBytes.size()));
    }

    XmlStringStore store({tempDir.generic_string()});

    EXPECT_EQ(store.Lookup("sample_text", "Version", 2), "1.0.2");
    EXPECT_FALSE(store.Lookup("sample_text", "Count", 0).has_value());
    EXPECT_EQ(store.Lookup("sample_text", "Greeting", 0), "Hello & Play");
    EXPECT_EQ(store.Lookup("sample_text", "Greeting", 1), "A>B");
    EXPECT_EQ(store.Lookup("sample_text", "Greeting", 2),
              "\xE4\xBD\xA0\xE5\xA5\xBD\xE5\x86\x92\xE9\x99\xA9\xE8\x80\x85");
    // Out-of-bounds lang index falls back to index 0
    EXPECT_EQ(store.Lookup("sample_text", "Greeting", 99), "Hello & Play");
    EXPECT_FALSE(store.Lookup("sample_text", "MissingKey", 0).has_value());

    EXPECT_EQ(store.Lookup("sample_axml", "Prompt", 2), "ZH_MSG");
    EXPECT_EQ(store.Lookup("sample_axml", "Prompt", 6), "EN_MSG");
    EXPECT_FALSE(store.Lookup("missing_file", "Prompt", 0).has_value());

    fs::remove_all(tempDir, ec);
}

TEST(SandboxResourceRegistryTest, MatchesCanonicalClosePathsAndRecyclesOldestFdsWithinLimit) {
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::temp_directory_path() / "inotia4_fd_recycle_test";
    std::error_code ec;
    fs::remove_all(tempDir, ec);
    const fs::path gameResDir = tempDir / "assets" / "game_res";
    fs::create_directories(gameResDir, ec);

    for (const char* name : {"a.bin", "b.bin", "c.bin"}) {
        std::ofstream ofs(gameResDir / name, std::ios::binary);
        ofs << "DATA_" << name;
    }

    SandboxResourceConfig cfg;
    cfg.filesDir = tempDir.generic_string();
    SandboxResourceRegistry registry(cfg, 2);

    int32_t offset = -1;
    int32_t length = -1;
    EXPECT_GE(registry.OpenAssetFd("a.bin", &offset, &length), 0);
    EXPECT_EQ(offset, 0);
    EXPECT_EQ(length, 10);
    EXPECT_GE(registry.OpenAssetFd("b.bin", &offset, &length), 0);
    EXPECT_EQ(registry.OpenFdCount(), 2u);

    // Closing via canonical relative path must match and close the FD opened via "a.bin".
    registry.CloseAssetFd("game_res/a.bin");
    EXPECT_EQ(registry.OpenFdCount(), 1u);

    // Opening beyond maxOpenFds (2) must recycle the oldest open FD cleanly without leaking.
    EXPECT_GE(registry.OpenAssetFd("a.bin", &offset, &length), 0);
    EXPECT_EQ(registry.OpenFdCount(), 2u);
    EXPECT_GE(registry.OpenAssetFd("c.bin", &offset, &length), 0);
    EXPECT_EQ(registry.OpenFdCount(), 2u);

    // Closing "b.bin" (already evicted) is a safe no-op; "a.bin" and "c.bin" remain tracked.
    registry.CloseAssetFd("b.bin");
    EXPECT_EQ(registry.OpenFdCount(), 2u);
    registry.CloseAssetFd("a.bin");
    EXPECT_EQ(registry.OpenFdCount(), 1u);
    registry.CloseAll();
    EXPECT_EQ(registry.OpenFdCount(), 0u);

    fs::remove_all(tempDir, ec);
}

TEST(PlatformHooksTest, RoutesCSoundManagerMethodsToAudioRouterAndSandboxAssets) {
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::temp_directory_path() / "inotia4_sound_jni_test";
    std::error_code ec;
    fs::remove_all(tempDir, ec);
    const fs::path bgmDir = tempDir / "assets" / "common" / "game_res" / "SOUND" / "BGM";
    const fs::path seDir = tempDir / "assets" / "common" / "game_res" / "SOUND" / "SE";
    fs::create_directories(bgmDir, ec);
    fs::create_directories(seDir, ec);
    {
        std::ofstream ofs(bgmDir / "BGM01.jpg", std::ios::binary);
        ofs << "OggS_BGM01";
    }
    {
        std::ofstream ofs(seDir / "A_Skill_01.jpg", std::ios::binary);
        ofs << "OggS_SE01";
    }

    SandboxResourceConfig resCfg;
    resCfg.filesDir = tempDir.generic_string();
    auto registry = std::make_shared<SandboxResourceRegistry>(resCfg);

    inotia4::bridge::audio::SilentAudioBackend audio;
    ASSERT_TRUE(audio.Initialize());

    JniRuntime rt;
    std::vector<std::string> unimplLogs;
    rt.SetLogCallback([&](JniLogLevel, std::string_view msg) {
        if (msg.find("[UNIMPL]") != std::string::npos) {
            unimplLogs.emplace_back(msg);
        }
    });

    RegisterSandboxJniHooks(rt, registry);
    PlatformJniCallbacks callbacks{};
    callbacks.resourceRegistry = registry;
    callbacks.audioBackend = &audio;
    RegisterPlatformJniHooks(rt, callbacks);

    JNIEnv* env = rt.Env();
    jclass sndCls = env->functions->FindClass(env, "com/com2us/wrapper/media/CSoundManager");
    ASSERT_NE(sndCls, nullptr);

    jmethodID createMid = env->functions->GetMethodID(env, sndCls, "soundCreate", "(Ljava/lang/String;Z)I");
    jmethodID prepareMid = env->functions->GetMethodID(env, sndCls, "soundPrepare", "(I)Z");
    jmethodID playMid = env->functions->GetMethodID(env, sndCls, "soundPlay", "(IZ)Z");
    jmethodID setVolMid = env->functions->GetMethodID(env, sndCls, "soundSetVolume", "(II)Z");
    jmethodID getVolMid = env->functions->GetMethodID(env, sndCls, "soundGetVolume", "(I)I");
    jmethodID pauseMid = env->functions->GetMethodID(env, sndCls, "soundPause", "(I)Z");
    jmethodID resumeMid = env->functions->GetMethodID(env, sndCls, "soundResume", "(I)Z");
    jmethodID stopMid = env->functions->GetMethodID(env, sndCls, "soundStop", "(I)Z");
    jmethodID closeMid = env->functions->GetMethodID(env, sndCls, "soundClose", "(I)Z");
    jmethodID destroyMid = env->functions->GetMethodID(env, sndCls, "soundDestroy", "(I)Z");
    jmethodID curPlayingMid = env->functions->GetMethodID(env, sndCls, "getCurrentPlaying", "(Z)I");
    jmethodID catGetVolMid = env->functions->GetMethodID(env, sndCls, "getVolume", "(Z)I");
    jmethodID catSetVolMid = env->functions->GetMethodID(env, sndCls, "setVolume", "(IZ)Z");
    jmethodID stopCurMid = env->functions->GetMethodID(env, sndCls, "stopCurrent", "(Z)V");
    jmethodID stopAllMid = env->functions->GetMethodID(env, sndCls, "stopAll", "(Z)V");

    // Missing / traversal / null path returns -1.
    jstring missingStr = env->functions->NewStringUTF(env, "SOUND/BGM/MISSING");
    jstring traversalStr = env->functions->NewStringUTF(env, "../secret");
    EXPECT_EQ(env->functions->CallIntMethod(env, nullptr, createMid, missingStr, JNI_TRUE), -1);
    EXPECT_EQ(env->functions->CallIntMethod(env, nullptr, createMid, traversalStr, JNI_FALSE), -1);
    EXPECT_EQ(env->functions->CallIntMethod(env, nullptr, createMid, nullptr, JNI_TRUE), -1);

    // Valid BGM & SE creation via virtual paths without .jpg suffix.
    jstring bgmStr = env->functions->NewStringUTF(env, "SOUND/BGM/BGM01");
    jstring seStr = env->functions->NewStringUTF(env, "SOUND/SE/A_Skill_01");
    const jint bgmId = env->functions->CallIntMethod(env, nullptr, createMid, bgmStr, JNI_TRUE);
    const jint seId = env->functions->CallIntMethod(env, nullptr, createMid, seStr, JNI_FALSE);
    ASSERT_GT(bgmId, 0);
    ASSERT_GT(seId, 0);
    EXPECT_NE(bgmId, seId);

    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, prepareMid, bgmId), JNI_TRUE);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, prepareMid, seId), JNI_TRUE);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, prepareMid, 99999), JNI_FALSE);

    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, playMid, bgmId, JNI_TRUE), JNI_TRUE);
    EXPECT_EQ(env->functions->CallIntMethod(env, nullptr, curPlayingMid, JNI_TRUE), bgmId);
    EXPECT_TRUE(audio.Snapshot().bgmPlaying);
    EXPECT_TRUE(audio.Snapshot().bgmLooping);
    EXPECT_NE(audio.Snapshot().currentBgmTrack.find("BGM01.jpg"), std::string::npos);

    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, setVolMid, bgmId, 80), JNI_TRUE);
    EXPECT_EQ(env->functions->CallIntMethod(env, nullptr, getVolMid, bgmId), 80);
    EXPECT_FLOAT_EQ(audio.Snapshot().bgmVolume, 0.8f);

    // Clamps out-of-range volume integers (0..100 scale).
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, setVolMid, seId, 255), JNI_TRUE);
    EXPECT_EQ(env->functions->CallIntMethod(env, nullptr, getVolMid, seId), 100);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, setVolMid, seId, -10), JNI_TRUE);
    EXPECT_EQ(env->functions->CallIntMethod(env, nullptr, getVolMid, seId), 0);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, setVolMid, 99999, 50), JNI_FALSE);
    EXPECT_EQ(env->functions->CallIntMethod(env, nullptr, getVolMid, 99999), -1);

    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, pauseMid, bgmId), JNI_TRUE);
    EXPECT_FALSE(audio.Snapshot().bgmPlaying);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, resumeMid, bgmId), JNI_TRUE);
    EXPECT_TRUE(audio.Snapshot().bgmPlaying);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, stopMid, bgmId), JNI_TRUE);
    EXPECT_FALSE(audio.Snapshot().bgmPlaying);
    EXPECT_EQ(env->functions->CallIntMethod(env, nullptr, curPlayingMid, JNI_TRUE), -1);

    // Category volume + stopCurrent / stopAll
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, playMid, seId, JNI_FALSE), JNI_TRUE);
    EXPECT_EQ(env->functions->CallIntMethod(env, nullptr, curPlayingMid, JNI_FALSE), seId);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, catSetVolMid, 40, JNI_FALSE), JNI_TRUE);
    EXPECT_EQ(env->functions->CallIntMethod(env, nullptr, catGetVolMid, JNI_FALSE), 40);
    EXPECT_EQ(env->functions->CallIntMethod(env, nullptr, getVolMid, seId), 40);
    env->functions->CallVoidMethod(env, nullptr, stopCurMid, JNI_FALSE);
    EXPECT_EQ(env->functions->CallIntMethod(env, nullptr, curPlayingMid, JNI_FALSE), -1);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, playMid, bgmId, JNI_TRUE), JNI_TRUE);
    env->functions->CallVoidMethod(env, nullptr, stopAllMid, JNI_TRUE);
    EXPECT_EQ(env->functions->CallIntMethod(env, nullptr, curPlayingMid, JNI_TRUE), -1);

    // soundDestroy and soundClose both release handles cleanly; double destroy returns false.
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, destroyMid, bgmId), JNI_TRUE);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, destroyMid, bgmId), JNI_FALSE);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, closeMid, seId), JNI_TRUE);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, closeMid, seId), JNI_FALSE);
    EXPECT_EQ(env->functions->CallBooleanMethod(env, nullptr, playMid, seId, JNI_FALSE), JNI_FALSE);
    EXPECT_EQ(audio.Snapshot().activeSoundHandles, 0u);
    EXPECT_TRUE(unimplLogs.empty());

    env->functions->DeleteLocalRef(env, missingStr);
    env->functions->DeleteLocalRef(env, traversalStr);
    env->functions->DeleteLocalRef(env, bgmStr);
    env->functions->DeleteLocalRef(env, seStr);
    fs::remove_all(tempDir, ec);
}

TEST(PlatformHooksTest, InAppV4MarketConnectForwardsOfflineCallbackAndAvoidsUnimpl) {
    g_marketListCb = MockMarketListCbRecord{};

    JniRuntime rt;
    std::vector<std::string> unimplLogs;
    rt.SetLogCallback([&](JniLogLevel, std::string_view msg) {
        if (msg.find("[UNIMPL]") != std::string::npos) {
            unimplLogs.emplace_back(msg);
        }
    });

    PlatformJniCallbacks callbacks{};
    callbacks.symbolLookup = [](std::string_view name) -> void* {
        if (name == "Java_com_com2us_module_inappv4_InAppV4_csMarketListCB") {
            return reinterpret_cast<void*>(&MockJavaInAppV4CsMarketListCB);
        }
        return nullptr;
    };
    RegisterPlatformJniHooks(rt, callbacks);

    JNIEnv* env = rt.Env();
    jclass iapCls = env->functions->FindClass(env, "com/com2us/module/inappv4/InAppV4");
    ASSERT_NE(iapCls, nullptr);
    jobject iapObj = rt.CreateInstance("com/com2us/module/inappv4/InAppV4");
    ASSERT_NE(iapObj, nullptr);

    jmethodID marketConnectMid = env->functions->GetMethodID(env, iapCls, "marketConnect", "(J)V");
    ASSERT_NE(marketConnectMid, nullptr);

    constexpr jlong kExpectedCbPtr = 0x123456789ABCDEF0LL;
    env->functions->CallVoidMethod(env, iapObj, marketConnectMid, kExpectedCbPtr);
    EXPECT_EQ(g_marketListCb.calls, 1);
    EXPECT_EQ(g_marketListCb.cbPtr, kExpectedCbPtr);
    EXPECT_NE(g_marketListCb.errType, 0);
    EXPECT_NE(g_marketListCb.errCode, 0);
    EXPECT_TRUE(g_marketListCb.errMsgNonNull);
    EXPECT_FALSE(g_marketListCb.errMsg.empty());
    EXPECT_EQ(g_marketListCb.marketList, nullptr);

    // Zero cbPtr should safely skip invoking native callback.
    env->functions->CallVoidMethod(env, iapObj, marketConnectMid, static_cast<jlong>(0));
    EXPECT_EQ(g_marketListCb.calls, 1);

    // Related harmless InAppV4 methods should be registered without emitting [UNIMPL].
    jmethodID setLifecycleMid = env->functions->GetMethodID(
        env, iapCls, "setIapV4LifecycleListener", "(J)V");
    jmethodID setMarketSelMid = env->functions->GetMethodID(
        env, iapCls, "setMarketSelection", "(I)V");
    jmethodID getSelectedMarketMid = env->functions->GetMethodID(
        env, iapCls, "getSelectedMarket", "()I");
    jmethodID getAccountUuidMid = env->functions->GetMethodID(
        env, iapCls, "getAccountUuid", "()Ljava/lang/String;");
    jmethodID getVersionMid = env->functions->GetStaticMethodID(
        env, iapCls, "getVersion", "()Ljava/lang/String;");
    ASSERT_NE(setLifecycleMid, nullptr);
    ASSERT_NE(setMarketSelMid, nullptr);
    ASSERT_NE(getSelectedMarketMid, nullptr);
    ASSERT_NE(getAccountUuidMid, nullptr);
    ASSERT_NE(getVersionMid, nullptr);

    env->functions->CallVoidMethod(env, iapObj, setLifecycleMid, kExpectedCbPtr);
    env->functions->CallVoidMethod(env, iapObj, setMarketSelMid, 0);
    EXPECT_EQ(env->functions->CallIntMethod(env, iapObj, getSelectedMarketMid), 0);

    jstring accountUuid = reinterpret_cast<jstring>(
        env->functions->CallObjectMethod(env, iapObj, getAccountUuidMid));
    ASSERT_NE(accountUuid, nullptr);
    jstring versionStr = reinterpret_cast<jstring>(
        env->functions->CallStaticObjectMethod(env, iapCls, getVersionMid));
    ASSERT_NE(versionStr, nullptr);
    EXPECT_FALSE(rt.GetStringUtf8(versionStr).empty());

    EXPECT_TRUE(unimplLogs.empty());

    env->functions->DeleteLocalRef(env, versionStr);
    env->functions->DeleteLocalRef(env, accountUuid);
    env->functions->DeleteLocalRef(env, iapObj);
    env->functions->DeleteLocalRef(env, iapCls);
    EXPECT_EQ(rt.ActiveLocalRefCount(), 0u);
}

TEST(PlatformHooksTest, ReportsOfflineActiveNetworkAndFailsFastHubBridgeAuth) {
    JniRuntime rt;
    std::vector<std::string> unimplLogs;
    rt.SetLogCallback([&](JniLogLevel, std::string_view msg) {
        if (msg.find("[UNIMPL]") != std::string::npos) {
            unimplLogs.emplace_back(msg);
        }
    });

    PlatformJniCallbacks callbacks{};
    RegisterPlatformJniHooks(rt, callbacks);

    JNIEnv* env = rt.Env();
    // Com2uS CCommonAPI.getActiveNetwork() uses 1 = offline/disconnected, 3 = WiFi.
    // All 8 NetworkStore_Enter shop/feature buttons short-circuit cleanly with popup 78 when == 1.
    jclass apiCls = env->functions->FindClass(env, "com/com2us/wrapper/common/CCommonAPI");
    ASSERT_NE(apiCls, nullptr);
    jmethodID getNetMid = env->functions->GetStaticMethodID(env, apiCls, "getActiveNetwork", "()I");
    ASSERT_NE(getNetMid, nullptr);
    EXPECT_EQ(env->functions->CallStaticIntMethod(env, apiCls, getNetMid), 1);

    // HubBridge.auth(JJ)I fallback fails fast with -100 (matching libgame.so's own auth() fallback)
    // so callers of C2S_HubBeginWithFlow() never wait forever for an unreachable callback.
    jclass hubCls = env->functions->FindClass(env, "com/com2us/peppermint/HubBridge");
    ASSERT_NE(hubCls, nullptr);
    jmethodID authMid = env->functions->GetStaticMethodID(env, hubCls, "auth", "(JJ)I");
    ASSERT_NE(authMid, nullptr);
    EXPECT_EQ(
        env->functions->CallStaticIntMethod(
            env, hubCls, authMid, static_cast<jlong>(0x1234), static_cast<jlong>(0)),
        -100);

    EXPECT_TRUE(unimplLogs.empty());

    env->functions->DeleteLocalRef(env, hubCls);
    env->functions->DeleteLocalRef(env, apiCls);
    EXPECT_EQ(rt.ActiveLocalRefCount(), 0u);
}

} // namespace
