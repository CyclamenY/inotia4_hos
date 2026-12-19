#ifndef INOTIA4_BRIDGE_JNI_BRIDGE_JNI_RUNTIME_H_
#define INOTIA4_BRIDGE_JNI_BRIDGE_JNI_RUNTIME_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "bridge/jni_bridge/jni_types.h"

namespace inotia4::bridge::jni_bridge {

enum class JniLogLevel {
    kDebug = 0,
    kInfo,
    kWarn,
    kError,
};

using JniLogCallback = std::function<void(JniLogLevel level, std::string_view message)>;

class JniRuntime;

// Unified C++ signature for registered fake Java method implementations.
// `thizOrClass` is the target object (for instance methods) or class (for static methods).
using JniMethodHandler = std::function<jvalue(
    JniRuntime& runtime,
    jobject thizOrClass,
    const std::vector<jvalue>& args)>;

enum class FakeObjectKind {
    kClass = 0,
    kString,
    kFileDescriptor,
    kDirectByteBuffer,
    kBooleanArray,
    kByteArray,
    kCharArray,
    kShortArray,
    kIntArray,
    kLongArray,
    kFloatArray,
    kDoubleArray,
    kObjectArray,
    kInstance,
};

struct FakeObject;

struct FakeMethodEntry {
    std::string className;
    std::string name;
    std::string signature;
    bool isStatic = false;
    bool implemented = false;
    JniMethodHandler handler;
};

struct FakeFieldEntry {
    std::string className;
    std::string name;
    std::string signature;
    bool isStatic = false;
    bool implemented = false;
    jvalue staticValue{};
    std::shared_ptr<FakeObject> staticObjectValue;
};

// Pure C++ fake JavaVM + JNIEnv runtime with zero HarmonyOS NDK dependencies.
// Thread-safe for reference management, class/method/field lookup, and logging.
class JniRuntime {
public:
    JniRuntime();
    ~JniRuntime();

    JniRuntime(const JniRuntime&) = delete;
    JniRuntime& operator=(const JniRuntime&) = delete;

    JavaVM* Vm() { return &vm_; }
    JNIEnv* Env() { return &env_; }

    void SetLogCallback(JniLogCallback callback);
    void EmitLog(JniLogLevel level, std::string_view message) const;

    // Class / method / field registration helpers (for CResource/CFunction/CCommonAPI hooks).
    jclass EnsureClass(std::string_view className);
    void RegisterMethodHandler(
        std::string_view className,
        std::string_view methodName,
        std::string_view signature,
        bool isStatic,
        JniMethodHandler handler);
    void RegisterStaticFieldDefault(
        std::string_view className,
        std::string_view fieldName,
        std::string_view signature,
        jvalue value,
        jobject objectRef = nullptr);

    // Fake object helpers for host callers & tests.
    jobject CreateFakeFileDescriptor(int fd, int64_t offset = 0, int64_t length = -1);
    int GetFileDescriptorFd(jobject fdObj) const;
    jobject CreateOwnedDirectByteBuffer(size_t capacity);
    jobject CreateInstance(std::string_view className);
    std::string GetStringUtf8(jstring str) const;

    // Diagnostics counters for unit tests.
    size_t ActiveLocalRefCount() const;
    size_t ActiveGlobalRefCount() const;
    size_t ActiveWeakGlobalRefCount() const;

    // Parses a JNI method descriptor like "(ILjava/lang/String;)[B" into parameter type chars.
    // Returns false if signature is malformed; otherwise `outParamTypes` holds one char per arg
    // ('Z','B','C','S','I','J','F','D','L','[') and `outReturnType` holds return char ('V', etc.).
    static bool ParseMethodSignature(
        std::string_view signature,
        std::vector<char>* outParamTypes,
        char* outReturnType);

private:
    struct RefSlot;
    struct WeakSlot;

    static JniRuntime* FromEnv(JNIEnv* env);
    static JniRuntime* FromVm(JavaVM* vm);

    void RegisterBuiltinClassesAndStubs();
    std::shared_ptr<FakeObject> ResolveObject(jobject obj) const;
    std::shared_ptr<FakeObject> ResolveClassObject(jclass cls) const;
    jobject AddLocalRefLocked(const std::shared_ptr<FakeObject>& obj);
    jobject AddGlobalRefLocked(const std::shared_ptr<FakeObject>& obj);
    jweak AddWeakGlobalRefLocked(const std::shared_ptr<FakeObject>& obj);
    void DeleteLocalRefLocked(jobject obj);

    std::string DescribeClassLocked(jclass cls) const;
    template <typename EntryT>
    EntryT* GetOrCreateMemberId(
        std::unordered_map<std::string, std::unique_ptr<EntryT>>& table,
        std::string_view opName,
        jclass cls,
        const char* name,
        const char* sig,
        bool isStatic);
    bool LookupMethodParamTypes(jmethodID methodId, std::vector<char>* outParamTypes) const;

    jvalue DispatchMethod(
        std::string_view callOp,
        jobject targetOrClass,
        jmethodID methodId,
        const std::vector<jvalue>& args);
    jvalue DispatchMethodVa(
        std::string_view callOp,
        jobject targetOrClass,
        jmethodID methodId,
        va_list args);
    jvalue DispatchMethodArray(
        std::string_view callOp,
        jobject targetOrClass,
        jmethodID methodId,
        const jvalue* args);

    void LogUnimplemented(
        std::string_view op,
        std::string_view className,
        std::string_view memberName,
        std::string_view signature) const;

    // Static vtable trampolines
    static jint VmDestroyJavaVM(JavaVM* vm);
    static jint VmAttachCurrentThread(JavaVM* vm, void** penv, void* args);
    static jint VmDetachCurrentThread(JavaVM* vm);
    static jint VmGetEnv(JavaVM* vm, void** penv, jint version);
    static jint VmAttachCurrentThreadAsDaemon(JavaVM* vm, void** penv, void* args);

    static jint EnvGetVersion(JNIEnv* env);
    static jclass EnvDefineClass(JNIEnv* env, const char* name, jobject loader, const jbyte* buf, jsize len);
    static jclass EnvFindClass(JNIEnv* env, const char* name);
    static jmethodID EnvFromReflectedMethod(JNIEnv* env, jobject method);
    static jfieldID EnvFromReflectedField(JNIEnv* env, jobject field);
    static jobject EnvToReflectedMethod(JNIEnv* env, jclass cls, jmethodID methodID, jboolean isStatic);
    static jclass EnvGetSuperclass(JNIEnv* env, jclass sub);
    static jboolean EnvIsAssignableFrom(JNIEnv* env, jclass sub, jclass sup);
    static jobject EnvToReflectedField(JNIEnv* env, jclass cls, jfieldID fieldID, jboolean isStatic);

    static jint EnvThrow(JNIEnv* env, jthrowable obj);
    static jint EnvThrowNew(JNIEnv* env, jclass clazz, const char* msg);
    static jthrowable EnvExceptionOccurred(JNIEnv* env);
    static void EnvExceptionDescribe(JNIEnv* env);
    static void EnvExceptionClear(JNIEnv* env);
    static void EnvFatalError(JNIEnv* env, const char* msg);

    static jint EnvPushLocalFrame(JNIEnv* env, jint capacity);
    static jobject EnvPopLocalFrame(JNIEnv* env, jobject result);
    static jobject EnvNewGlobalRef(JNIEnv* env, jobject lobj);
    static void EnvDeleteGlobalRef(JNIEnv* env, jobject gref);
    static void EnvDeleteLocalRef(JNIEnv* env, jobject obj);
    static jboolean EnvIsSameObject(JNIEnv* env, jobject obj1, jobject obj2);
    static jobject EnvNewLocalRef(JNIEnv* env, jobject ref);
    static jint EnvEnsureLocalCapacity(JNIEnv* env, jint capacity);

    static jobject EnvAllocObject(JNIEnv* env, jclass clazz);
    static jobject EnvNewObject(JNIEnv* env, jclass clazz, jmethodID methodID, ...);
    static jobject EnvNewObjectV(JNIEnv* env, jclass clazz, jmethodID methodID, va_list args);
    static jobject EnvNewObjectA(JNIEnv* env, jclass clazz, jmethodID methodID, const jvalue* args);

    static jclass EnvGetObjectClass(JNIEnv* env, jobject obj);
    static jboolean EnvIsInstanceOf(JNIEnv* env, jobject obj, jclass clazz);
    static jmethodID EnvGetMethodID(JNIEnv* env, jclass clazz, const char* name, const char* sig);
    static jmethodID EnvGetStaticMethodID(JNIEnv* env, jclass clazz, const char* name, const char* sig);
    static jfieldID EnvGetFieldID(JNIEnv* env, jclass clazz, const char* name, const char* sig);
    static jfieldID EnvGetStaticFieldID(JNIEnv* env, jclass clazz, const char* name, const char* sig);

    static jstring EnvNewString(JNIEnv* env, const jchar* unicode, jsize len);
    static jsize EnvGetStringLength(JNIEnv* env, jstring str);
    static const jchar* EnvGetStringChars(JNIEnv* env, jstring str, jboolean* isCopy);
    static void EnvReleaseStringChars(JNIEnv* env, jstring str, const jchar* chars);
    static jstring EnvNewStringUTF(JNIEnv* env, const char* utf);
    static jsize EnvGetStringUTFLength(JNIEnv* env, jstring str);
    static const char* EnvGetStringUTFChars(JNIEnv* env, jstring str, jboolean* isCopy);
    static void EnvReleaseStringUTFChars(JNIEnv* env, jstring str, const char* chars);
    static void EnvGetStringRegion(JNIEnv* env, jstring str, jsize start, jsize len, jchar* buf);
    static void EnvGetStringUTFRegion(JNIEnv* env, jstring str, jsize start, jsize len, char* buf);
    static const jchar* EnvGetStringCritical(JNIEnv* env, jstring string, jboolean* isCopy);
    static void EnvReleaseStringCritical(JNIEnv* env, jstring string, const jchar* cstring);
    static jlong EnvGetStringUTFLengthAsLong(JNIEnv* env, jstring str);

    static jsize EnvGetArrayLength(JNIEnv* env, jarray array);
    static jobjectArray EnvNewObjectArray(JNIEnv* env, jsize len, jclass clazz, jobject init);
    static jobject EnvGetObjectArrayElement(JNIEnv* env, jobjectArray array, jsize index);
    static void EnvSetObjectArrayElement(JNIEnv* env, jobjectArray array, jsize index, jobject val);

    static jint EnvRegisterNatives(JNIEnv* env, jclass clazz, const JNINativeMethod* methods, jint nMethods);
    static jint EnvUnregisterNatives(JNIEnv* env, jclass clazz);
    static jint EnvMonitorEnter(JNIEnv* env, jobject obj);
    static jint EnvMonitorExit(JNIEnv* env, jobject obj);
    static jint EnvGetJavaVM(JNIEnv* env, JavaVM** vm);

    static void* EnvGetPrimitiveArrayCritical(JNIEnv* env, jarray array, jboolean* isCopy);
    static void EnvReleasePrimitiveArrayCritical(JNIEnv* env, jarray array, void* carray, jint mode);

    static jweak EnvNewWeakGlobalRef(JNIEnv* env, jobject obj);
    static void EnvDeleteWeakGlobalRef(JNIEnv* env, jweak ref);
    static jboolean EnvExceptionCheck(JNIEnv* env);

    static jobject EnvNewDirectByteBuffer(JNIEnv* env, void* address, jlong capacity);
    static void* EnvGetDirectBufferAddress(JNIEnv* env, jobject buf);
    static jlong EnvGetDirectBufferCapacity(JNIEnv* env, jobject buf);
    static jobjectRefType EnvGetObjectRefType(JNIEnv* env, jobject obj);
    static jobject EnvGetModule(JNIEnv* env, jclass clazz);
    static jboolean EnvIsVirtualThread(JNIEnv* env, jobject obj);

    static const JNINativeInterface_* BuildNativeInterface();
    static const JNIInvokeInterface_* BuildInvokeInterface();

    friend struct JniTableOps;

    JavaVM vm_{};
    JNIEnv env_{};

    mutable std::mutex mutex_;
    JniLogCallback logCallback_;

    // Persistent class objects indexed by internal class name ("com/com2us/...").
    std::unordered_map<std::string, std::shared_ptr<FakeObject>> classes_;
    // Method / field registries indexed by "className\nname\nsig\nS|I".
    std::unordered_map<std::string, std::unique_ptr<FakeMethodEntry>> methods_;
    std::unordered_map<std::string, std::unique_ptr<FakeFieldEntry>> fields_;

    // Active reference tables.
    std::vector<std::vector<RefSlot*>> localFrames_;
    std::unordered_set<RefSlot*> localRefSet_;
    std::unordered_set<RefSlot*> globalRefSet_;
    std::unordered_set<WeakSlot*> weakRefSet_;

    // Pending exception state (managed as global reference ownership).
    std::shared_ptr<FakeObject> pendingException_;
};

} // namespace inotia4::bridge::jni_bridge

#endif // INOTIA4_BRIDGE_JNI_BRIDGE_JNI_RUNTIME_H_
