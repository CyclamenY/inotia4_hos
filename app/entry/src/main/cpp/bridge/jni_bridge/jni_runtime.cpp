#include "bridge/jni_bridge/jni_runtime.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <sstream>
#include <utility>

#include "bridge/jni_bridge/jni_inventory.h"

namespace inotia4::bridge::jni_bridge {

struct FakeObject {
    FakeObjectKind kind = FakeObjectKind::kInstance;
    std::string className;

    // kString
    std::string utf8;
    std::u16string utf16;

    // kFileDescriptor
    int fd = -1;
    int64_t fdOffset = 0;
    int64_t fdLength = -1;

    // Enum constants (e.g. ModuleManager$SERVER_STATE)
    int32_t enumOrdinal = 0;
    std::string enumName;

    // kDirectByteBuffer
    void* externalBuffer = nullptr;
    std::vector<uint8_t> ownedBuffer;
    jlong bufferCapacity = 0;

    // Primitive arrays (separate typed vectors for strict alignment/C++ object lifetime)
    std::vector<jboolean> boolElems;
    std::vector<jbyte> byteElems;
    std::vector<jchar> charElems;
    std::vector<jshort> shortElems;
    std::vector<jint> intElems;
    std::vector<jlong> longElems;
    std::vector<jfloat> floatElems;
    std::vector<jdouble> doubleElems;

    // kObjectArray
    std::string elementClassName;
    std::vector<std::shared_ptr<FakeObject>> objectElems;

    // Instance fields keyed by "fieldName\nsig"
    std::unordered_map<std::string, jvalue> instanceFields;
    std::unordered_map<std::string, std::shared_ptr<FakeObject>> instanceObjectFields;
};

struct JniRuntime::RefSlot {
    jobjectRefType type = JNILocalRefType;
    std::shared_ptr<FakeObject> object;
};

struct JniRuntime::WeakSlot {
    std::weak_ptr<FakeObject> object;
};

namespace {

template <FakeObjectKind Kind>
struct PrimitiveArrayTraits;

template <>
struct PrimitiveArrayTraits<FakeObjectKind::kBooleanArray> {
    using Elem = jboolean;
    static std::vector<Elem>& Vec(FakeObject& obj) { return obj.boolElems; }
};
template <>
struct PrimitiveArrayTraits<FakeObjectKind::kByteArray> {
    using Elem = jbyte;
    static std::vector<Elem>& Vec(FakeObject& obj) { return obj.byteElems; }
};
template <>
struct PrimitiveArrayTraits<FakeObjectKind::kCharArray> {
    using Elem = jchar;
    static std::vector<Elem>& Vec(FakeObject& obj) { return obj.charElems; }
};
template <>
struct PrimitiveArrayTraits<FakeObjectKind::kShortArray> {
    using Elem = jshort;
    static std::vector<Elem>& Vec(FakeObject& obj) { return obj.shortElems; }
};
template <>
struct PrimitiveArrayTraits<FakeObjectKind::kIntArray> {
    using Elem = jint;
    static std::vector<Elem>& Vec(FakeObject& obj) { return obj.intElems; }
};
template <>
struct PrimitiveArrayTraits<FakeObjectKind::kLongArray> {
    using Elem = jlong;
    static std::vector<Elem>& Vec(FakeObject& obj) { return obj.longElems; }
};
template <>
struct PrimitiveArrayTraits<FakeObjectKind::kFloatArray> {
    using Elem = jfloat;
    static std::vector<Elem>& Vec(FakeObject& obj) { return obj.floatElems; }
};
template <>
struct PrimitiveArrayTraits<FakeObjectKind::kDoubleArray> {
    using Elem = jdouble;
    static std::vector<Elem>& Vec(FakeObject& obj) { return obj.doubleElems; }
};

std::string MakeMemberKey(
    std::string_view className,
    std::string_view name,
    std::string_view sig,
    bool isStatic) {
    std::string key;
    key.reserve(className.size() + name.size() + sig.size() + 4);
    key.append(className);
    key.push_back('\n');
    key.append(name);
    key.push_back('\n');
    key.append(sig);
    key.push_back('\n');
    key.push_back(isStatic ? 'S' : 'I');
    return key;
}

std::string MakeInstanceFieldSlotKey(std::string_view name, std::string_view sig) {
    std::string key;
    key.reserve(name.size() + sig.size() + 1);
    key.append(name);
    key.push_back('\n');
    key.append(sig);
    return key;
}

std::u16string Utf8ToUtf16(std::string_view utf8) {
    std::u16string out;
    size_t i = 0;
    while (i < utf8.size()) {
        uint32_t cp = 0;
        const uint8_t b0 = static_cast<uint8_t>(utf8[i]);
        if (b0 < 0x80) {
            cp = b0;
            i += 1;
        } else if ((b0 & 0xE0) == 0xC0 && i + 1 < utf8.size()) {
            cp = ((b0 & 0x1F) << 6) | (static_cast<uint8_t>(utf8[i + 1]) & 0x3F);
            i += 2;
        } else if ((b0 & 0xF0) == 0xE0 && i + 2 < utf8.size()) {
            cp = ((b0 & 0x0F) << 12) |
                 ((static_cast<uint8_t>(utf8[i + 1]) & 0x3F) << 6) |
                 (static_cast<uint8_t>(utf8[i + 2]) & 0x3F);
            i += 3;
        } else if ((b0 & 0xF8) == 0xF0 && i + 3 < utf8.size()) {
            cp = ((b0 & 0x07) << 18) |
                 ((static_cast<uint8_t>(utf8[i + 1]) & 0x3F) << 12) |
                 ((static_cast<uint8_t>(utf8[i + 2]) & 0x3F) << 6) |
                 (static_cast<uint8_t>(utf8[i + 3]) & 0x3F);
            i += 4;
        } else {
            cp = 0xFFFD;
            i += 1;
        }
        if (cp <= 0xFFFF) {
            out.push_back(static_cast<char16_t>(cp));
        } else {
            cp -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
        }
    }
    return out;
}

std::string Utf16ToUtf8(const jchar* chars, jsize len) {
    if (chars == nullptr || len <= 0) {
        return {};
    }
    std::string out;
    for (jsize i = 0; i < len; ++i) {
        uint32_t cp = chars[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < len) {
            const uint32_t low = chars[i + 1];
            if (low >= 0xDC00 && low <= 0xDFFF) {
                cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                ++i;
            }
        }
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

template <typename T>
T ExtractFieldValue(const jvalue& v);

template <> jboolean ExtractFieldValue<jboolean>(const jvalue& v) { return v.z; }
template <> jbyte ExtractFieldValue<jbyte>(const jvalue& v) { return v.b; }
template <> jchar ExtractFieldValue<jchar>(const jvalue& v) { return v.c; }
template <> jshort ExtractFieldValue<jshort>(const jvalue& v) { return v.s; }
template <> jint ExtractFieldValue<jint>(const jvalue& v) { return v.i; }
template <> jlong ExtractFieldValue<jlong>(const jvalue& v) { return v.j; }
template <> jfloat ExtractFieldValue<jfloat>(const jvalue& v) { return v.f; }
template <> jdouble ExtractFieldValue<jdouble>(const jvalue& v) { return v.d; }

template <typename T>
jvalue PackFieldValue(T val);

template <> jvalue PackFieldValue<jboolean>(jboolean val) { jvalue v{}; v.z = val; return v; }
template <> jvalue PackFieldValue<jbyte>(jbyte val) { jvalue v{}; v.b = val; return v; }
template <> jvalue PackFieldValue<jchar>(jchar val) { jvalue v{}; v.c = val; return v; }
template <> jvalue PackFieldValue<jshort>(jshort val) { jvalue v{}; v.s = val; return v; }
template <> jvalue PackFieldValue<jint>(jint val) { jvalue v{}; v.i = val; return v; }
template <> jvalue PackFieldValue<jlong>(jlong val) { jvalue v{}; v.j = val; return v; }
template <> jvalue PackFieldValue<jfloat>(jfloat val) { jvalue v{}; v.f = val; return v; }
template <> jvalue PackFieldValue<jdouble>(jdouble val) { jvalue v{}; v.d = val; return v; }

bool IsValidPrimitiveArrayKind(FakeObjectKind kind, size_t elemSize) {
    switch (kind) {
        case FakeObjectKind::kBooleanArray: return elemSize == sizeof(jboolean);
        case FakeObjectKind::kByteArray: return elemSize == sizeof(jbyte);
        case FakeObjectKind::kCharArray: return elemSize == sizeof(jchar);
        case FakeObjectKind::kShortArray: return elemSize == sizeof(jshort);
        case FakeObjectKind::kIntArray: return elemSize == sizeof(jint);
        case FakeObjectKind::kLongArray: return elemSize == sizeof(jlong);
        case FakeObjectKind::kFloatArray: return elemSize == sizeof(jfloat);
        case FakeObjectKind::kDoubleArray: return elemSize == sizeof(jdouble);
        default: return false;
    }
}

void* GetRawArrayBufferPtr(FakeObject& obj, size_t* outByteSize) {
    switch (obj.kind) {
        case FakeObjectKind::kBooleanArray:
            if (outByteSize) *outByteSize = obj.boolElems.size() * sizeof(jboolean);
            return obj.boolElems.data();
        case FakeObjectKind::kByteArray:
            if (outByteSize) *outByteSize = obj.byteElems.size() * sizeof(jbyte);
            return obj.byteElems.data();
        case FakeObjectKind::kCharArray:
            if (outByteSize) *outByteSize = obj.charElems.size() * sizeof(jchar);
            return obj.charElems.data();
        case FakeObjectKind::kShortArray:
            if (outByteSize) *outByteSize = obj.shortElems.size() * sizeof(jshort);
            return obj.shortElems.data();
        case FakeObjectKind::kIntArray:
            if (outByteSize) *outByteSize = obj.intElems.size() * sizeof(jint);
            return obj.intElems.data();
        case FakeObjectKind::kLongArray:
            if (outByteSize) *outByteSize = obj.longElems.size() * sizeof(jlong);
            return obj.longElems.data();
        case FakeObjectKind::kFloatArray:
            if (outByteSize) *outByteSize = obj.floatElems.size() * sizeof(jfloat);
            return obj.floatElems.data();
        case FakeObjectKind::kDoubleArray:
            if (outByteSize) *outByteSize = obj.doubleElems.size() * sizeof(jdouble);
            return obj.doubleElems.data();
        default:
            if (outByteSize) *outByteSize = 0;
            return nullptr;
    }
}

} // namespace

JniRuntime::JniRuntime() {
    vm_.functions = BuildInvokeInterface();
    vm_.reservedContext = this;
    env_.functions = BuildNativeInterface();
    env_.reservedContext = this;
    localFrames_.emplace_back();
    RegisterBuiltinClassesAndStubs();
}

JniRuntime::~JniRuntime() {
    std::lock_guard<std::mutex> lock(mutex_);
    pendingException_.reset();
    for (RefSlot* slot : localRefSet_) {
        delete slot;
    }
    localRefSet_.clear();
    localFrames_.clear();
    for (RefSlot* slot : globalRefSet_) {
        delete slot;
    }
    globalRefSet_.clear();
    for (WeakSlot* slot : weakRefSet_) {
        delete slot;
    }
    weakRefSet_.clear();
}

void JniRuntime::SetLogCallback(JniLogCallback callback) {
    std::lock_guard<std::mutex> lock(mutex_);
    logCallback_ = std::move(callback);
}

void JniRuntime::EmitLog(JniLogLevel level, std::string_view message) const {
    JniLogCallback cb;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cb = logCallback_;
    }
    if (cb) {
        cb(level, message);
    }
}

void JniRuntime::LogUnimplemented(
    std::string_view op,
    std::string_view className,
    std::string_view memberName,
    std::string_view signature) const {
    std::ostringstream oss;
    oss << "[UNIMPL] " << op
        << " class=" << (className.empty() ? "<null>" : className)
        << " member=" << (memberName.empty() ? "<null>" : memberName)
        << " sig=" << (signature.empty() ? "<null>" : signature);
    EmitLog(JniLogLevel::kWarn, oss.str());
}

JniRuntime* JniRuntime::FromEnv(JNIEnv* env) {
    return env != nullptr ? static_cast<JniRuntime*>(env->reservedContext) : nullptr;
}

JniRuntime* JniRuntime::FromVm(JavaVM* vm) {
    return vm != nullptr ? static_cast<JniRuntime*>(vm->reservedContext) : nullptr;
}

void JniRuntime::RegisterBuiltinClassesAndStubs() {
    size_t targetCount = 0;
    const auto* targets = GetFindClassTargets(&targetCount);
    for (size_t i = 0; i < targetCount; ++i) {
        auto clsObj = std::make_shared<FakeObject>();
        clsObj->kind = FakeObjectKind::kClass;
        clsObj->className = targets[i].className;
        classes_.emplace(targets[i].className, std::move(clsObj));
    }

    // Helper base classes referenced by signatures/Object[] creation.
    for (const char* helperCls : {"java/lang/Object", "java/nio/ByteBuffer"}) {
        auto clsObj = std::make_shared<FakeObject>();
        clsObj->kind = FakeObjectKind::kClass;
        clsObj->className = helperCls;
        classes_.emplace(helperCls, std::move(clsObj));
    }

    // Offline enum constants for ModuleManager$SERVER_STATE.
    constexpr const char* kServerStateClass = "com/com2us/module/manager/ModuleManager$SERVER_STATE";
    constexpr const char* kServerStateSig = "Lcom/com2us/module/manager/ModuleManager$SERVER_STATE;";
    const char* serverStates[] = {
        "NONE", "LIVE", "TEST", "SANDBOX", "OFFLINE", "MAINTENANCE",
        "FORCE_CLIENT_UPDATE", "LIVE_SERVER", "SANDBOX_SERVER", "STAGING_SERVER"
    };
    for (size_t idx = 0; idx < std::size(serverStates); ++idx) {
        auto enumObj = std::make_shared<FakeObject>();
        enumObj->kind = FakeObjectKind::kInstance;
        enumObj->className = kServerStateClass;
        enumObj->enumName = serverStates[idx];
        enumObj->enumOrdinal = static_cast<int32_t>(idx);

        auto field = std::make_unique<FakeFieldEntry>();
        field->className = kServerStateClass;
        field->name = serverStates[idx];
        field->signature = kServerStateSig;
        field->isStatic = true;
        field->implemented = true;
        field->staticObjectValue = std::move(enumObj);
        fields_.emplace(
            MakeMemberKey(kServerStateClass, serverStates[idx], kServerStateSig, true),
            std::move(field));
    }

    // java/lang/String basics
    RegisterMethodHandler(
        "java/lang/String", "length", "()I", false,
        [](JniRuntime& rt, jobject thiz, const std::vector<jvalue>&) {
            jvalue out{};
            out.i = rt.EnvGetStringLength(rt.Env(), reinterpret_cast<jstring>(thiz));
            return out;
        });

    // java/io/FileDescriptor descriptor field metadata
    {
        auto fdField = std::make_unique<FakeFieldEntry>();
        fdField->className = "java/io/FileDescriptor";
        fdField->name = "descriptor";
        fdField->signature = "I";
        fdField->isStatic = false;
        fdField->implemented = true;
        fields_.emplace(
            MakeMemberKey("java/io/FileDescriptor", "descriptor", "I", false),
            std::move(fdField));
    }

    // Offline defaults for ModuleManager$SERVER_STATE & WrapperStatistics
    RegisterMethodHandler(
        kServerStateClass, "ordinal", "()I", false,
        [](JniRuntime& rt, jobject thiz, const std::vector<jvalue>&) {
            jvalue out{};
            auto obj = rt.ResolveObject(thiz);
            out.i = obj != nullptr ? obj->enumOrdinal : 0;
            return out;
        });
    RegisterMethodHandler(
        kServerStateClass, "name", "()Ljava/lang/String;", false,
        [](JniRuntime& rt, jobject thiz, const std::vector<jvalue>&) {
            jvalue out{};
            auto obj = rt.ResolveObject(thiz);
            const char* label = (obj != nullptr && !obj->enumName.empty()) ? obj->enumName.c_str() : "OFFLINE";
            out.l = rt.EnvNewStringUTF(rt.Env(), label);
            return out;
        });
    RegisterMethodHandler(
        "com/com2us/wrapper/WrapperStatistics", "setServerId", "(Ljava/lang/String;)V", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return jvalue{}; });
    RegisterMethodHandler(
        "com/com2us/wrapper/WrapperStatistics", "setGameLanguage", "(Ljava/lang/String;)V", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return jvalue{}; });
}

jclass JniRuntime::EnsureClass(std::string_view className) {
    if (className.empty()) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = classes_.find(std::string(className));
    if (it == classes_.end()) {
        auto clsObj = std::make_shared<FakeObject>();
        clsObj->kind = FakeObjectKind::kClass;
        clsObj->className = std::string(className);
        it = classes_.emplace(std::string(className), std::move(clsObj)).first;
    }
    return reinterpret_cast<jclass>(AddLocalRefLocked(it->second));
}

void JniRuntime::RegisterMethodHandler(
    std::string_view className,
    std::string_view methodName,
    std::string_view signature,
    bool isStatic,
    JniMethodHandler handler) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (classes_.find(std::string(className)) == classes_.end()) {
        auto clsObj = std::make_shared<FakeObject>();
        clsObj->kind = FakeObjectKind::kClass;
        clsObj->className = std::string(className);
        classes_.emplace(std::string(className), std::move(clsObj));
    }
    const std::string key = MakeMemberKey(className, methodName, signature, isStatic);
    auto it = methods_.find(key);
    if (it != methods_.end()) {
        // Update in place so previously handed-out jmethodID pointers remain valid.
        it->second->implemented = true;
        it->second->handler = std::move(handler);
        return;
    }
    auto entry = std::make_unique<FakeMethodEntry>();
    entry->className = std::string(className);
    entry->name = std::string(methodName);
    entry->signature = std::string(signature);
    entry->isStatic = isStatic;
    entry->implemented = true;
    entry->handler = std::move(handler);
    methods_.emplace(key, std::move(entry));
}

void JniRuntime::RegisterStaticFieldDefault(
    std::string_view className,
    std::string_view fieldName,
    std::string_view signature,
    jvalue value,
    jobject objectRef) {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string key = MakeMemberKey(className, fieldName, signature, true);
    auto it = fields_.find(key);
    if (it != fields_.end()) {
        // Update in place so previously handed-out jfieldID pointers remain valid.
        it->second->implemented = true;
        it->second->staticValue = value;
        it->second->staticObjectValue = objectRef != nullptr ? ResolveObject(objectRef) : nullptr;
        return;
    }
    auto entry = std::make_unique<FakeFieldEntry>();
    entry->className = std::string(className);
    entry->name = std::string(fieldName);
    entry->signature = std::string(signature);
    entry->isStatic = true;
    entry->implemented = true;
    entry->staticValue = value;
    if (objectRef != nullptr) {
        entry->staticObjectValue = ResolveObject(objectRef);
    }
    fields_.emplace(key, std::move(entry));
}

jobject JniRuntime::CreateFakeFileDescriptor(int fd, int64_t offset, int64_t length) {
    auto obj = std::make_shared<FakeObject>();
    obj->kind = FakeObjectKind::kFileDescriptor;
    obj->className = "java/io/FileDescriptor";
    obj->fd = fd;
    obj->fdOffset = offset;
    obj->fdLength = length;
    std::lock_guard<std::mutex> lock(mutex_);
    return AddLocalRefLocked(obj);
}

int JniRuntime::GetFileDescriptorFd(jobject fdObj) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto obj = ResolveObject(fdObj);
    if (obj == nullptr || obj->kind != FakeObjectKind::kFileDescriptor) {
        return -1;
    }
    return obj->fd;
}

jobject JniRuntime::CreateOwnedDirectByteBuffer(size_t capacity) {
    auto obj = std::make_shared<FakeObject>();
    obj->kind = FakeObjectKind::kDirectByteBuffer;
    obj->className = "java/nio/ByteBuffer";
    obj->ownedBuffer.assign(capacity, 0);
    obj->bufferCapacity = static_cast<jlong>(capacity);
    std::lock_guard<std::mutex> lock(mutex_);
    return AddLocalRefLocked(obj);
}

jobject JniRuntime::CreateInstance(std::string_view className) {
    auto obj = std::make_shared<FakeObject>();
    obj->kind = FakeObjectKind::kInstance;
    obj->className = std::string(className);
    std::lock_guard<std::mutex> lock(mutex_);
    if (classes_.find(obj->className) == classes_.end()) {
        auto clsObj = std::make_shared<FakeObject>();
        clsObj->kind = FakeObjectKind::kClass;
        clsObj->className = obj->className;
        classes_.emplace(obj->className, std::move(clsObj));
    }
    return AddLocalRefLocked(obj);
}

std::string JniRuntime::GetStringUtf8(jstring str) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto obj = ResolveObject(str);
    if (obj == nullptr || obj->kind != FakeObjectKind::kString) {
        return {};
    }
    return obj->utf8;
}

size_t JniRuntime::ActiveLocalRefCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return localRefSet_.size();
}

size_t JniRuntime::ActiveGlobalRefCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return globalRefSet_.size();
}

size_t JniRuntime::ActiveWeakGlobalRefCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return weakRefSet_.size();
}

bool JniRuntime::ParseMethodSignature(
    std::string_view signature,
    std::vector<char>* outParamTypes,
    char* outReturnType) {
    if (outParamTypes != nullptr) {
        outParamTypes->clear();
    }
    if (signature.size() < 3 || signature.front() != '(') {
        return false;
    }
    size_t pos = 1;
    while (pos < signature.size() && signature[pos] != ')') {
        const char ch = signature[pos];
        if (ch == 'Z' || ch == 'B' || ch == 'C' || ch == 'S' ||
            ch == 'I' || ch == 'J' || ch == 'F' || ch == 'D') {
            if (outParamTypes != nullptr) outParamTypes->push_back(ch);
            ++pos;
        } else if (ch == 'L') {
            const size_t semi = signature.find(';', pos + 1);
            if (semi == std::string_view::npos) {
                return false;
            }
            if (outParamTypes != nullptr) outParamTypes->push_back('L');
            pos = semi + 1;
        } else if (ch == '[') {
            if (outParamTypes != nullptr) outParamTypes->push_back('[');
            while (pos < signature.size() && signature[pos] == '[') {
                ++pos;
            }
            if (pos >= signature.size()) {
                return false;
            }
            if (signature[pos] == 'L') {
                const size_t semi = signature.find(';', pos + 1);
                if (semi == std::string_view::npos) {
                    return false;
                }
                pos = semi + 1;
            } else {
                ++pos;
            }
        } else {
            return false;
        }
    }
    if (pos >= signature.size() || signature[pos] != ')' || pos + 1 >= signature.size()) {
        return false;
    }
    if (outReturnType != nullptr) {
        *outReturnType = signature[pos + 1];
    }
    return true;
}

std::shared_ptr<FakeObject> JniRuntime::ResolveObject(jobject obj) const {
    if (obj == nullptr) {
        return nullptr;
    }
    auto* asRef = reinterpret_cast<RefSlot*>(obj);
    if (localRefSet_.find(asRef) != localRefSet_.end() ||
        globalRefSet_.find(asRef) != globalRefSet_.end()) {
        return asRef->object;
    }
    auto* asWeak = reinterpret_cast<WeakSlot*>(obj);
    if (weakRefSet_.find(asWeak) != weakRefSet_.end()) {
        return asWeak->object.lock();
    }
    return nullptr;
}

std::shared_ptr<FakeObject> JniRuntime::ResolveClassObject(jclass cls) const {
    auto obj = ResolveObject(cls);
    if (obj == nullptr || obj->kind != FakeObjectKind::kClass) {
        return nullptr;
    }
    return obj;
}

jobject JniRuntime::AddLocalRefLocked(const std::shared_ptr<FakeObject>& obj) {
    if (obj == nullptr) {
        return nullptr;
    }
    if (localFrames_.empty()) {
        localFrames_.emplace_back();
    }
    auto* slot = new RefSlot{JNILocalRefType, obj};
    localRefSet_.insert(slot);
    localFrames_.back().push_back(slot);
    return reinterpret_cast<jobject>(slot);
}

jobject JniRuntime::AddGlobalRefLocked(const std::shared_ptr<FakeObject>& obj) {
    if (obj == nullptr) {
        return nullptr;
    }
    auto* slot = new RefSlot{JNIGlobalRefType, obj};
    globalRefSet_.insert(slot);
    return reinterpret_cast<jobject>(slot);
}

jweak JniRuntime::AddWeakGlobalRefLocked(const std::shared_ptr<FakeObject>& obj) {
    if (obj == nullptr) {
        return nullptr;
    }
    auto* slot = new WeakSlot{obj};
    weakRefSet_.insert(slot);
    return reinterpret_cast<jweak>(slot);
}

void JniRuntime::DeleteLocalRefLocked(jobject obj) {
    if (obj == nullptr) {
        return;
    }
    auto* slot = reinterpret_cast<RefSlot*>(obj);
    auto it = localRefSet_.find(slot);
    if (it == localRefSet_.end()) {
        return;
    }
    localRefSet_.erase(it);
    for (auto frameIt = localFrames_.rbegin(); frameIt != localFrames_.rend(); ++frameIt) {
        auto& frame = *frameIt;
        auto vecIt = std::find(frame.begin(), frame.end(), slot);
        if (vecIt != frame.end()) {
            frame.erase(vecIt);
            break;
        }
    }
    delete slot;
}

std::string JniRuntime::DescribeClassLocked(jclass cls) const {
    auto obj = ResolveClassObject(cls);
    return obj != nullptr ? obj->className : std::string();
}

template <typename EntryT>
EntryT* JniRuntime::GetOrCreateMemberId(
    std::unordered_map<std::string, std::unique_ptr<EntryT>>& table,
    std::string_view opName,
    jclass cls,
    const char* name,
    const char* sig,
    bool isStatic) {
    const std::string memberName = name != nullptr ? name : "";
    const std::string signature = sig != nullptr ? sig : "";
    std::string className;
    EntryT* resultPtr = nullptr;
    bool shouldLogUnimpl = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        className = DescribeClassLocked(cls);
        if (className.empty() || memberName.empty() || signature.empty()) {
            shouldLogUnimpl = true;
        } else {
            const std::string key = MakeMemberKey(className, memberName, signature, isStatic);
            auto it = table.find(key);
            if (it == table.end()) {
                auto entry = std::make_unique<EntryT>();
                entry->className = className;
                entry->name = memberName;
                entry->signature = signature;
                entry->isStatic = isStatic;
                entry->implemented = false;
                it = table.emplace(key, std::move(entry)).first;
            }
            resultPtr = it->second.get();
            shouldLogUnimpl = !resultPtr->implemented;
        }
    }
    if (shouldLogUnimpl) {
        LogUnimplemented(opName, className, memberName, signature);
    }
    return resultPtr;
}

bool JniRuntime::LookupMethodParamTypes(
    jmethodID methodId,
    std::vector<char>* outParamTypes) const {
    if (methodId == nullptr || outParamTypes == nullptr) {
        return false;
    }
    std::string sigCopy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        sigCopy = reinterpret_cast<const FakeMethodEntry*>(methodId)->signature;
    }
    char retType = 'V';
    return ParseMethodSignature(sigCopy, outParamTypes, &retType);
}

jvalue JniRuntime::DispatchMethod(
    std::string_view callOp,
    jobject targetOrClass,
    jmethodID methodId,
    const std::vector<jvalue>& args) {
    if (methodId == nullptr) {
        std::string clsName;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto obj = ResolveObject(targetOrClass);
            if (obj != nullptr) {
                clsName = obj->className;
            }
        }
        LogUnimplemented(callOp, clsName, "<null_methodID>", "");
        jvalue zero{};
        zero.j = 0;
        return zero;
    }

    JniMethodHandler handlerCopy;
    std::string className;
    std::string methodName;
    std::string signature;
    bool implemented = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto* entry = reinterpret_cast<const FakeMethodEntry*>(methodId);
        className = entry->className;
        methodName = entry->name;
        signature = entry->signature;
        implemented = entry->implemented;
        handlerCopy = entry->handler;
    }

    if (implemented && handlerCopy) {
        return handlerCopy(*this, targetOrClass, args);
    }

    LogUnimplemented(callOp, className, methodName, signature);
    jvalue zero{};
    zero.j = 0;
    return zero;
}

jvalue JniRuntime::DispatchMethodVa(
    std::string_view callOp,
    jobject targetOrClass,
    jmethodID methodId,
    va_list args) {
    std::vector<jvalue> unpacked;
    std::vector<char> paramTypes;
    if (LookupMethodParamTypes(methodId, &paramTypes)) {
        unpacked.reserve(paramTypes.size());
        for (char t : paramTypes) {
            jvalue v{};
            switch (t) {
                case 'Z': v.z = static_cast<jboolean>(va_arg(args, int) != 0); break;
                case 'B': v.b = static_cast<jbyte>(va_arg(args, int)); break;
                case 'C': v.c = static_cast<jchar>(va_arg(args, int)); break;
                case 'S': v.s = static_cast<jshort>(va_arg(args, int)); break;
                case 'I': v.i = static_cast<jint>(va_arg(args, int)); break;
                case 'J': v.j = va_arg(args, jlong); break;
                case 'F': v.f = static_cast<jfloat>(va_arg(args, double)); break;
                case 'D': v.d = va_arg(args, jdouble); break;
                case 'L':
                case '[':
                default:
                    v.l = va_arg(args, jobject);
                    break;
            }
            unpacked.push_back(v);
        }
    }
    return DispatchMethod(callOp, targetOrClass, methodId, unpacked);
}

jvalue JniRuntime::DispatchMethodArray(
    std::string_view callOp,
    jobject targetOrClass,
    jmethodID methodId,
    const jvalue* args) {
    std::vector<jvalue> unpacked;
    std::vector<char> paramTypes;
    if (args != nullptr && LookupMethodParamTypes(methodId, &paramTypes)) {
        unpacked.assign(args, args + paramTypes.size());
    }
    return DispatchMethod(callOp, targetOrClass, methodId, unpacked);
}

// --- JavaVM implementation ---

jint JniRuntime::VmDestroyJavaVM(JavaVM* /*vm*/) {
    return JNI_OK;
}

jint JniRuntime::VmAttachCurrentThread(JavaVM* vm, void** penv, void* /*args*/) {
    auto* rt = FromVm(vm);
    if (rt == nullptr || penv == nullptr) {
        return JNI_ERR;
    }
    *penv = rt->Env();
    return JNI_OK;
}

jint JniRuntime::VmDetachCurrentThread(JavaVM* /*vm*/) {
    return JNI_OK;
}

jint JniRuntime::VmGetEnv(JavaVM* vm, void** penv, jint version) {
    auto* rt = FromVm(vm);
    if (rt == nullptr || penv == nullptr) {
        return JNI_ERR;
    }
    if (version != JNI_VERSION_1_1 && version != JNI_VERSION_1_2 &&
        version != JNI_VERSION_1_4 && version != JNI_VERSION_1_6) {
        *penv = nullptr;
        return JNI_EVERSION;
    }
    *penv = rt->Env();
    return JNI_OK;
}

jint JniRuntime::VmAttachCurrentThreadAsDaemon(JavaVM* vm, void** penv, void* args) {
    return VmAttachCurrentThread(vm, penv, args);
}

// --- JNIEnv core implementation ---

jint JniRuntime::EnvGetVersion(JNIEnv* /*env*/) {
    return JNI_VERSION_1_6;
}

jclass JniRuntime::EnvDefineClass(JNIEnv* env, const char* name, jobject /*loader*/, const jbyte* /*buf*/, jsize /*len*/) {
    if (auto* rt = FromEnv(env)) {
        rt->LogUnimplemented("DefineClass", name != nullptr ? name : "", "", "");
    }
    return nullptr;
}

jclass JniRuntime::EnvFindClass(JNIEnv* env, const char* name) {
    auto* rt = FromEnv(env);
    if (rt == nullptr) {
        return nullptr;
    }
    if (name == nullptr || name[0] == '\0') {
        rt->LogUnimplemented("FindClass", "", "", "");
        return nullptr;
    }
    std::shared_ptr<FakeObject> found;
    {
        std::lock_guard<std::mutex> lock(rt->mutex_);
        auto it = rt->classes_.find(name);
        if (it != rt->classes_.end()) {
            found = it->second;
            return reinterpret_cast<jclass>(rt->AddLocalRefLocked(found));
        }
    }
    rt->LogUnimplemented("FindClass", name, "", "");
    return nullptr;
}

jmethodID JniRuntime::EnvFromReflectedMethod(JNIEnv* env, jobject /*method*/) {
    if (auto* rt = FromEnv(env)) rt->LogUnimplemented("FromReflectedMethod", "", "", "");
    return nullptr;
}

jfieldID JniRuntime::EnvFromReflectedField(JNIEnv* env, jobject /*field*/) {
    if (auto* rt = FromEnv(env)) rt->LogUnimplemented("FromReflectedField", "", "", "");
    return nullptr;
}

jobject JniRuntime::EnvToReflectedMethod(JNIEnv* env, jclass cls, jmethodID /*methodID*/, jboolean /*isStatic*/) {
    if (auto* rt = FromEnv(env)) {
        std::string clsName;
        {
            std::lock_guard<std::mutex> lock(rt->mutex_);
            clsName = rt->DescribeClassLocked(cls);
        }
        rt->LogUnimplemented("ToReflectedMethod", clsName, "", "");
    }
    return nullptr;
}

jclass JniRuntime::EnvGetSuperclass(JNIEnv* env, jclass sub) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || sub == nullptr) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    const auto clsName = rt->DescribeClassLocked(sub);
    if (clsName == "java/lang/Object" || clsName.empty()) {
        return nullptr;
    }
    auto it = rt->classes_.find("java/lang/Object");
    return it != rt->classes_.end() ? reinterpret_cast<jclass>(rt->AddLocalRefLocked(it->second)) : nullptr;
}

jboolean JniRuntime::EnvIsAssignableFrom(JNIEnv* env, jclass sub, jclass sup) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || sub == nullptr || sup == nullptr) {
        return JNI_FALSE;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    const auto subName = rt->DescribeClassLocked(sub);
    const auto supName = rt->DescribeClassLocked(sup);
    if (subName.empty() || supName.empty()) {
        return JNI_FALSE;
    }
    return (subName == supName || supName == "java/lang/Object") ? JNI_TRUE : JNI_FALSE;
}

jobject JniRuntime::EnvToReflectedField(JNIEnv* env, jclass /*cls*/, jfieldID /*fieldID*/, jboolean /*isStatic*/) {
    if (auto* rt = FromEnv(env)) rt->LogUnimplemented("ToReflectedField", "", "", "");
    return nullptr;
}

jint JniRuntime::EnvThrow(JNIEnv* env, jthrowable obj) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || obj == nullptr) {
        return JNI_ERR;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    rt->pendingException_ = rt->ResolveObject(obj);
    return JNI_OK;
}

jint JniRuntime::EnvThrowNew(JNIEnv* env, jclass clazz, const char* msg) {
    auto* rt = FromEnv(env);
    if (rt == nullptr) {
        return JNI_ERR;
    }
    std::string clsName;
    {
        std::lock_guard<std::mutex> lock(rt->mutex_);
        clsName = rt->DescribeClassLocked(clazz);
        auto exObj = std::make_shared<FakeObject>();
        exObj->kind = FakeObjectKind::kInstance;
        exObj->className = clsName.empty() ? "java/lang/RuntimeException" : clsName;
        exObj->utf8 = msg != nullptr ? msg : "";
        rt->pendingException_ = std::move(exObj);
    }
    std::ostringstream oss;
    oss << "ThrowNew class=" << (clsName.empty() ? "<null>" : clsName)
        << " msg=" << (msg != nullptr ? msg : "");
    rt->EmitLog(JniLogLevel::kWarn, oss.str());
    return JNI_OK;
}

jthrowable JniRuntime::EnvExceptionOccurred(JNIEnv* env) {
    auto* rt = FromEnv(env);
    if (rt == nullptr) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    return rt->pendingException_ != nullptr
        ? reinterpret_cast<jthrowable>(rt->AddLocalRefLocked(rt->pendingException_))
        : nullptr;
}

void JniRuntime::EnvExceptionDescribe(JNIEnv* env) {
    auto* rt = FromEnv(env);
    if (rt == nullptr) {
        return;
    }
    std::string desc;
    {
        std::lock_guard<std::mutex> lock(rt->mutex_);
        if (rt->pendingException_ != nullptr) {
            desc = rt->pendingException_->className + ": " + rt->pendingException_->utf8;
        }
    }
    if (!desc.empty()) {
        rt->EmitLog(JniLogLevel::kError, std::string("ExceptionDescribe ") + desc);
    }
}

void JniRuntime::EnvExceptionClear(JNIEnv* env) {
    auto* rt = FromEnv(env);
    if (rt == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    rt->pendingException_.reset();
}

void JniRuntime::EnvFatalError(JNIEnv* env, const char* msg) {
    if (auto* rt = FromEnv(env)) {
        rt->EmitLog(JniLogLevel::kError, std::string("FatalError: ") + (msg != nullptr ? msg : ""));
    }
}

jint JniRuntime::EnvPushLocalFrame(JNIEnv* env, jint /*capacity*/) {
    auto* rt = FromEnv(env);
    if (rt == nullptr) {
        return JNI_ERR;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    rt->localFrames_.emplace_back();
    return JNI_OK;
}

jobject JniRuntime::EnvPopLocalFrame(JNIEnv* env, jobject result) {
    auto* rt = FromEnv(env);
    if (rt == nullptr) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    std::shared_ptr<FakeObject> preserved;
    if (result != nullptr) {
        preserved = rt->ResolveObject(result);
    }
    if (rt->localFrames_.size() > 1) {
        auto frame = std::move(rt->localFrames_.back());
        rt->localFrames_.pop_back();
        for (RefSlot* slot : frame) {
            rt->localRefSet_.erase(slot);
            delete slot;
        }
    } else if (!rt->localFrames_.empty()) {
        for (RefSlot* slot : rt->localFrames_.back()) {
            rt->localRefSet_.erase(slot);
            delete slot;
        }
        rt->localFrames_.back().clear();
    }
    return preserved != nullptr ? rt->AddLocalRefLocked(preserved) : nullptr;
}

jobject JniRuntime::EnvNewGlobalRef(JNIEnv* env, jobject lobj) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || lobj == nullptr) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    return rt->AddGlobalRefLocked(rt->ResolveObject(lobj));
}

void JniRuntime::EnvDeleteGlobalRef(JNIEnv* env, jobject gref) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || gref == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    auto* slot = reinterpret_cast<RefSlot*>(gref);
    auto it = rt->globalRefSet_.find(slot);
    if (it != rt->globalRefSet_.end()) {
        rt->globalRefSet_.erase(it);
        delete slot;
    }
}

void JniRuntime::EnvDeleteLocalRef(JNIEnv* env, jobject obj) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || obj == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    rt->DeleteLocalRefLocked(obj);
}

jboolean JniRuntime::EnvIsSameObject(JNIEnv* env, jobject obj1, jobject obj2) {
    if (obj1 == obj2) {
        return JNI_TRUE;
    }
    auto* rt = FromEnv(env);
    if (rt == nullptr) {
        return JNI_FALSE;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    const auto a = rt->ResolveObject(obj1);
    const auto b = rt->ResolveObject(obj2);
    return a.get() == b.get() ? JNI_TRUE : JNI_FALSE;
}

jobject JniRuntime::EnvNewLocalRef(JNIEnv* env, jobject ref) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || ref == nullptr) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    return rt->AddLocalRefLocked(rt->ResolveObject(ref));
}

jint JniRuntime::EnvEnsureLocalCapacity(JNIEnv* /*env*/, jint capacity) {
    return capacity >= 0 ? JNI_OK : JNI_ERR;
}

jobject JniRuntime::EnvAllocObject(JNIEnv* env, jclass clazz) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || clazz == nullptr) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    const auto clsName = rt->DescribeClassLocked(clazz);
    if (clsName.empty()) {
        return nullptr;
    }
    auto obj = std::make_shared<FakeObject>();
    if (clsName == "java/lang/String") {
        obj->kind = FakeObjectKind::kString;
    } else if (clsName == "java/io/FileDescriptor") {
        obj->kind = FakeObjectKind::kFileDescriptor;
    } else if (clsName == "java/nio/ByteBuffer") {
        obj->kind = FakeObjectKind::kDirectByteBuffer;
    } else {
        obj->kind = FakeObjectKind::kInstance;
    }
    obj->className = clsName;
    return rt->AddLocalRefLocked(obj);
}

jobject JniRuntime::EnvNewObject(JNIEnv* env, jclass clazz, jmethodID methodID, ...) {
    va_list args;
    va_start(args, methodID);
    jobject res = EnvNewObjectV(env, clazz, methodID, args);
    va_end(args);
    return res;
}

jobject JniRuntime::EnvNewObjectV(JNIEnv* env, jclass clazz, jmethodID methodID, va_list args) {
    jobject obj = EnvAllocObject(env, clazz);
    if (obj != nullptr && methodID != nullptr) {
        if (auto* rt = FromEnv(env)) {
            rt->DispatchMethodVa("NewObjectV", obj, methodID, args);
        }
    }
    return obj;
}

jobject JniRuntime::EnvNewObjectA(JNIEnv* env, jclass clazz, jmethodID methodID, const jvalue* args) {
    jobject obj = EnvAllocObject(env, clazz);
    if (obj != nullptr && methodID != nullptr) {
        if (auto* rt = FromEnv(env)) {
            rt->DispatchMethodArray("NewObjectA", obj, methodID, args);
        }
    }
    return obj;
}

jclass JniRuntime::EnvGetObjectClass(JNIEnv* env, jobject obj) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || obj == nullptr) {
        return nullptr;
    }
    std::string clsName;
    {
        std::lock_guard<std::mutex> lock(rt->mutex_);
        auto target = rt->ResolveObject(obj);
        if (target == nullptr) {
            return nullptr;
        }
        clsName = target->className.empty() ? "java/lang/Object" : target->className;
    }
    return rt->EnsureClass(clsName);
}

jboolean JniRuntime::EnvIsInstanceOf(JNIEnv* env, jobject obj, jclass clazz) {
    if (obj == nullptr) {
        return JNI_TRUE;
    }
    auto* rt = FromEnv(env);
    if (rt == nullptr || clazz == nullptr) {
        return JNI_FALSE;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    auto target = rt->ResolveObject(obj);
    const auto clsName = rt->DescribeClassLocked(clazz);
    if (target == nullptr || clsName.empty()) {
        return JNI_FALSE;
    }
    return (target->className == clsName || clsName == "java/lang/Object") ? JNI_TRUE : JNI_FALSE;
}

jmethodID JniRuntime::EnvGetMethodID(JNIEnv* env, jclass clazz, const char* name, const char* sig) {
    auto* rt = FromEnv(env);
    return rt != nullptr
        ? reinterpret_cast<jmethodID>(rt->GetOrCreateMemberId(rt->methods_, "GetMethodID", clazz, name, sig, false))
        : nullptr;
}

jmethodID JniRuntime::EnvGetStaticMethodID(JNIEnv* env, jclass clazz, const char* name, const char* sig) {
    auto* rt = FromEnv(env);
    return rt != nullptr
        ? reinterpret_cast<jmethodID>(rt->GetOrCreateMemberId(rt->methods_, "GetStaticMethodID", clazz, name, sig, true))
        : nullptr;
}

jfieldID JniRuntime::EnvGetFieldID(JNIEnv* env, jclass clazz, const char* name, const char* sig) {
    auto* rt = FromEnv(env);
    return rt != nullptr
        ? reinterpret_cast<jfieldID>(rt->GetOrCreateMemberId(rt->fields_, "GetFieldID", clazz, name, sig, false))
        : nullptr;
}

jfieldID JniRuntime::EnvGetStaticFieldID(JNIEnv* env, jclass clazz, const char* name, const char* sig) {
    auto* rt = FromEnv(env);
    return rt != nullptr
        ? reinterpret_cast<jfieldID>(rt->GetOrCreateMemberId(rt->fields_, "GetStaticFieldID", clazz, name, sig, true))
        : nullptr;
}

// --- Strings ---

jstring JniRuntime::EnvNewString(JNIEnv* env, const jchar* unicode, jsize len) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || unicode == nullptr || len < 0) {
        return nullptr;
    }
    auto strObj = std::make_shared<FakeObject>();
    strObj->kind = FakeObjectKind::kString;
    strObj->className = "java/lang/String";
    strObj->utf16.assign(reinterpret_cast<const char16_t*>(unicode), static_cast<size_t>(len));
    strObj->utf8 = Utf16ToUtf8(unicode, len);
    std::lock_guard<std::mutex> lock(rt->mutex_);
    return reinterpret_cast<jstring>(rt->AddLocalRefLocked(strObj));
}

jsize JniRuntime::EnvGetStringLength(JNIEnv* env, jstring str) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || str == nullptr) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    auto obj = rt->ResolveObject(str);
    if (obj == nullptr || obj->kind != FakeObjectKind::kString) {
        return 0;
    }
    return static_cast<jsize>(obj->utf16.size());
}

const jchar* JniRuntime::EnvGetStringChars(JNIEnv* env, jstring str, jboolean* isCopy) {
    if (isCopy != nullptr) {
        *isCopy = JNI_FALSE;
    }
    auto* rt = FromEnv(env);
    if (rt == nullptr || str == nullptr) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    auto obj = rt->ResolveObject(str);
    if (obj == nullptr || obj->kind != FakeObjectKind::kString) {
        return nullptr;
    }
    return reinterpret_cast<const jchar*>(obj->utf16.c_str());
}

void JniRuntime::EnvReleaseStringChars(JNIEnv* /*env*/, jstring /*str*/, const jchar* /*chars*/) {}

jstring JniRuntime::EnvNewStringUTF(JNIEnv* env, const char* utf) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || utf == nullptr) {
        return nullptr;
    }
    auto strObj = std::make_shared<FakeObject>();
    strObj->kind = FakeObjectKind::kString;
    strObj->className = "java/lang/String";
    strObj->utf8 = utf;
    strObj->utf16 = Utf8ToUtf16(strObj->utf8);
    std::lock_guard<std::mutex> lock(rt->mutex_);
    return reinterpret_cast<jstring>(rt->AddLocalRefLocked(strObj));
}

jsize JniRuntime::EnvGetStringUTFLength(JNIEnv* env, jstring str) {
    return static_cast<jsize>(EnvGetStringUTFLengthAsLong(env, str));
}

const char* JniRuntime::EnvGetStringUTFChars(JNIEnv* env, jstring str, jboolean* isCopy) {
    if (isCopy != nullptr) {
        *isCopy = JNI_FALSE;
    }
    auto* rt = FromEnv(env);
    if (rt == nullptr || str == nullptr) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    auto obj = rt->ResolveObject(str);
    if (obj == nullptr || obj->kind != FakeObjectKind::kString) {
        return nullptr;
    }
    return obj->utf8.c_str();
}

void JniRuntime::EnvReleaseStringUTFChars(JNIEnv* /*env*/, jstring /*str*/, const char* /*chars*/) {}

void JniRuntime::EnvGetStringRegion(JNIEnv* env, jstring str, jsize start, jsize len, jchar* buf) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || str == nullptr || buf == nullptr || start < 0 || len <= 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    auto obj = rt->ResolveObject(str);
    if (obj == nullptr || obj->kind != FakeObjectKind::kString) {
        return;
    }
    if (static_cast<size_t>(start) + static_cast<size_t>(len) > obj->utf16.size()) {
        return;
    }
    std::memcpy(buf, obj->utf16.data() + start, static_cast<size_t>(len) * sizeof(jchar));
}

void JniRuntime::EnvGetStringUTFRegion(JNIEnv* env, jstring str, jsize start, jsize len, char* buf) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || str == nullptr || buf == nullptr || start < 0 || len < 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    auto obj = rt->ResolveObject(str);
    if (obj == nullptr || obj->kind != FakeObjectKind::kString) {
        return;
    }
    if (static_cast<size_t>(start) > obj->utf16.size() ||
        static_cast<size_t>(start) + static_cast<size_t>(len) > obj->utf16.size()) {
        return;
    }
    const std::string slice = Utf16ToUtf8(
        reinterpret_cast<const jchar*>(obj->utf16.data() + start), len);
    std::memcpy(buf, slice.data(), slice.size());
    buf[slice.size()] = '\0';
}

const jchar* JniRuntime::EnvGetStringCritical(JNIEnv* env, jstring string, jboolean* isCopy) {
    return EnvGetStringChars(env, string, isCopy);
}

void JniRuntime::EnvReleaseStringCritical(JNIEnv* env, jstring string, const jchar* cstring) {
    EnvReleaseStringChars(env, string, cstring);
}

jlong JniRuntime::EnvGetStringUTFLengthAsLong(JNIEnv* env, jstring str) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || str == nullptr) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    auto obj = rt->ResolveObject(str);
    if (obj == nullptr || obj->kind != FakeObjectKind::kString) {
        return 0;
    }
    return static_cast<jlong>(obj->utf8.size());
}

// --- Arrays ---

jsize JniRuntime::EnvGetArrayLength(JNIEnv* env, jarray array) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || array == nullptr) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    auto obj = rt->ResolveObject(array);
    if (obj == nullptr) {
        return 0;
    }
    switch (obj->kind) {
        case FakeObjectKind::kBooleanArray: return static_cast<jsize>(obj->boolElems.size());
        case FakeObjectKind::kByteArray: return static_cast<jsize>(obj->byteElems.size());
        case FakeObjectKind::kCharArray: return static_cast<jsize>(obj->charElems.size());
        case FakeObjectKind::kShortArray: return static_cast<jsize>(obj->shortElems.size());
        case FakeObjectKind::kIntArray: return static_cast<jsize>(obj->intElems.size());
        case FakeObjectKind::kLongArray: return static_cast<jsize>(obj->longElems.size());
        case FakeObjectKind::kFloatArray: return static_cast<jsize>(obj->floatElems.size());
        case FakeObjectKind::kDoubleArray: return static_cast<jsize>(obj->doubleElems.size());
        case FakeObjectKind::kObjectArray: return static_cast<jsize>(obj->objectElems.size());
        default: return 0;
    }
}

jobjectArray JniRuntime::EnvNewObjectArray(JNIEnv* env, jsize len, jclass clazz, jobject init) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || len < 0) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    const auto elemCls = rt->DescribeClassLocked(clazz);
    auto initObj = rt->ResolveObject(init);
    auto arr = std::make_shared<FakeObject>();
    arr->kind = FakeObjectKind::kObjectArray;
    arr->className = "[L" + (elemCls.empty() ? "java/lang/Object" : elemCls) + ";";
    arr->elementClassName = elemCls;
    arr->objectElems.assign(static_cast<size_t>(len), initObj);
    return reinterpret_cast<jobjectArray>(rt->AddLocalRefLocked(arr));
}

jobject JniRuntime::EnvGetObjectArrayElement(JNIEnv* env, jobjectArray array, jsize index) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || array == nullptr || index < 0) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    auto obj = rt->ResolveObject(array);
    if (obj == nullptr || obj->kind != FakeObjectKind::kObjectArray ||
        static_cast<size_t>(index) >= obj->objectElems.size()) {
        return nullptr;
    }
    return rt->AddLocalRefLocked(obj->objectElems[static_cast<size_t>(index)]);
}

void JniRuntime::EnvSetObjectArrayElement(JNIEnv* env, jobjectArray array, jsize index, jobject val) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || array == nullptr || index < 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    auto obj = rt->ResolveObject(array);
    if (obj == nullptr || obj->kind != FakeObjectKind::kObjectArray ||
        static_cast<size_t>(index) >= obj->objectElems.size()) {
        return;
    }
    obj->objectElems[static_cast<size_t>(index)] = rt->ResolveObject(val);
}

// --- Native registration / monitors / VM / critical / weak / ByteBuffer ---

jint JniRuntime::EnvRegisterNatives(JNIEnv* env, jclass clazz, const JNINativeMethod* methods, jint nMethods) {
    auto* rt = FromEnv(env);
    if (rt == nullptr) {
        return JNI_ERR;
    }
    std::string clsName;
    {
        std::lock_guard<std::mutex> lock(rt->mutex_);
        clsName = rt->DescribeClassLocked(clazz);
    }
    for (jint i = 0; i < nMethods && methods != nullptr; ++i) {
        std::ostringstream oss;
        oss << "RegisterNatives class=" << (clsName.empty() ? "<null>" : clsName)
            << " method=" << (methods[i].name != nullptr ? methods[i].name : "")
            << " sig=" << (methods[i].signature != nullptr ? methods[i].signature : "");
        rt->EmitLog(JniLogLevel::kInfo, oss.str());
    }
    return JNI_OK;
}

jint JniRuntime::EnvUnregisterNatives(JNIEnv* /*env*/, jclass /*clazz*/) {
    return JNI_OK;
}

jint JniRuntime::EnvMonitorEnter(JNIEnv* /*env*/, jobject /*obj*/) {
    return JNI_OK;
}

jint JniRuntime::EnvMonitorExit(JNIEnv* /*env*/, jobject /*obj*/) {
    return JNI_OK;
}

jint JniRuntime::EnvGetJavaVM(JNIEnv* env, JavaVM** vm) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || vm == nullptr) {
        return JNI_ERR;
    }
    *vm = rt->Vm();
    return JNI_OK;
}

void* JniRuntime::EnvGetPrimitiveArrayCritical(JNIEnv* env, jarray array, jboolean* isCopy) {
    if (isCopy != nullptr) {
        *isCopy = JNI_FALSE;
    }
    auto* rt = FromEnv(env);
    if (rt == nullptr || array == nullptr) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    auto obj = rt->ResolveObject(array);
    if (obj == nullptr) {
        return nullptr;
    }
    size_t unused = 0;
    return GetRawArrayBufferPtr(*obj, &unused);
}

void JniRuntime::EnvReleasePrimitiveArrayCritical(JNIEnv* /*env*/, jarray /*array*/, void* /*carray*/, jint /*mode*/) {}

jweak JniRuntime::EnvNewWeakGlobalRef(JNIEnv* env, jobject obj) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || obj == nullptr) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    return rt->AddWeakGlobalRefLocked(rt->ResolveObject(obj));
}

void JniRuntime::EnvDeleteWeakGlobalRef(JNIEnv* env, jweak ref) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || ref == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    auto* slot = reinterpret_cast<WeakSlot*>(ref);
    auto it = rt->weakRefSet_.find(slot);
    if (it != rt->weakRefSet_.end()) {
        rt->weakRefSet_.erase(it);
        delete slot;
    }
}

jboolean JniRuntime::EnvExceptionCheck(JNIEnv* env) {
    auto* rt = FromEnv(env);
    if (rt == nullptr) {
        return JNI_FALSE;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    return rt->pendingException_ != nullptr ? JNI_TRUE : JNI_FALSE;
}

jobject JniRuntime::EnvNewDirectByteBuffer(JNIEnv* env, void* address, jlong capacity) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || address == nullptr || capacity < 0) {
        return nullptr;
    }
    auto obj = std::make_shared<FakeObject>();
    obj->kind = FakeObjectKind::kDirectByteBuffer;
    obj->className = "java/nio/ByteBuffer";
    obj->externalBuffer = address;
    obj->bufferCapacity = capacity;
    std::lock_guard<std::mutex> lock(rt->mutex_);
    return rt->AddLocalRefLocked(obj);
}

void* JniRuntime::EnvGetDirectBufferAddress(JNIEnv* env, jobject buf) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || buf == nullptr) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    auto obj = rt->ResolveObject(buf);
    if (obj == nullptr || obj->kind != FakeObjectKind::kDirectByteBuffer) {
        return nullptr;
    }
    return obj->externalBuffer != nullptr ? obj->externalBuffer : obj->ownedBuffer.data();
}

jlong JniRuntime::EnvGetDirectBufferCapacity(JNIEnv* env, jobject buf) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || buf == nullptr) {
        return -1;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    auto obj = rt->ResolveObject(buf);
    if (obj == nullptr || obj->kind != FakeObjectKind::kDirectByteBuffer) {
        return -1;
    }
    return obj->bufferCapacity;
}

jobjectRefType JniRuntime::EnvGetObjectRefType(JNIEnv* env, jobject obj) {
    auto* rt = FromEnv(env);
    if (rt == nullptr || obj == nullptr) {
        return JNIInvalidRefType;
    }
    std::lock_guard<std::mutex> lock(rt->mutex_);
    auto* asRef = reinterpret_cast<RefSlot*>(obj);
    if (rt->localRefSet_.find(asRef) != rt->localRefSet_.end()) {
        return JNILocalRefType;
    }
    if (rt->globalRefSet_.find(asRef) != rt->globalRefSet_.end()) {
        return JNIGlobalRefType;
    }
    auto* asWeak = reinterpret_cast<WeakSlot*>(obj);
    if (rt->weakRefSet_.find(asWeak) != rt->weakRefSet_.end()) {
        return JNIWeakGlobalRefType;
    }
    return JNIInvalidRefType;
}

jobject JniRuntime::EnvGetModule(JNIEnv* /*env*/, jclass /*clazz*/) {
    return nullptr;
}

jboolean JniRuntime::EnvIsVirtualThread(JNIEnv* /*env*/, jobject /*obj*/) {
    return JNI_FALSE;
}

// --- Templated method / field / primitive array vtable dispatchers ---

namespace {

template <typename R>
R ZeroReturn() {
    return R{};
}

template <typename R>
R ExtractReturnValue(const jvalue& v);

template <> jobject ExtractReturnValue<jobject>(const jvalue& v) { return v.l; }
template <> jboolean ExtractReturnValue<jboolean>(const jvalue& v) { return v.z; }
template <> jbyte ExtractReturnValue<jbyte>(const jvalue& v) { return v.b; }
template <> jchar ExtractReturnValue<jchar>(const jvalue& v) { return v.c; }
template <> jshort ExtractReturnValue<jshort>(const jvalue& v) { return v.s; }
template <> jint ExtractReturnValue<jint>(const jvalue& v) { return v.i; }
template <> jlong ExtractReturnValue<jlong>(const jvalue& v) { return v.j; }
template <> jfloat ExtractReturnValue<jfloat>(const jvalue& v) { return v.f; }
template <> jdouble ExtractReturnValue<jdouble>(const jvalue& v) { return v.d; }

} // namespace

// Helper accessors exposed within translation unit via JniRuntime::FromEnv + friend-like static helpers
struct JniTableOps {
    template <typename R>
    static R CallMethod(JNIEnv* env, jobject obj, jmethodID mid, ...) {
        va_list args;
        va_start(args, mid);
        const R ret = CallMethodV<R>(env, obj, mid, args);
        va_end(args);
        return ret;
    }

    static void CallVoidMethod(JNIEnv* env, jobject obj, jmethodID mid, ...) {
        va_list args;
        va_start(args, mid);
        CallVoidMethodV(env, obj, mid, args);
        va_end(args);
    }

    template <typename R>
    static R CallMethodV(JNIEnv* env, jobject obj, jmethodID mid, va_list args) {
        auto* rt = JniRuntime::FromEnv(env);
        if (rt == nullptr) {
            return ZeroReturn<R>();
        }
        return ExtractReturnValue<R>(rt->DispatchMethodVa("CallMethod", obj, mid, args));
    }

    static void CallVoidMethodV(JNIEnv* env, jobject obj, jmethodID mid, va_list args) {
        if (auto* rt = JniRuntime::FromEnv(env)) {
            rt->DispatchMethodVa("CallVoidMethod", obj, mid, args);
        }
    }

    template <typename R>
    static R CallMethodA(JNIEnv* env, jobject obj, jmethodID mid, const jvalue* args) {
        auto* rt = JniRuntime::FromEnv(env);
        if (rt == nullptr) {
            return ZeroReturn<R>();
        }
        return ExtractReturnValue<R>(rt->DispatchMethodArray("CallMethodA", obj, mid, args));
    }

    static void CallVoidMethodA(JNIEnv* env, jobject obj, jmethodID mid, const jvalue* args) {
        if (auto* rt = JniRuntime::FromEnv(env)) {
            rt->DispatchMethodArray("CallVoidMethodA", obj, mid, args);
        }
    }

    template <typename R>
    static R CallNonvirtualMethod(JNIEnv* env, jobject obj, jclass /*cls*/, jmethodID mid, ...) {
        va_list args;
        va_start(args, mid);
        const R ret = CallMethodV<R>(env, obj, mid, args);
        va_end(args);
        return ret;
    }

    static void CallNonvirtualVoidMethod(JNIEnv* env, jobject obj, jclass /*cls*/, jmethodID mid, ...) {
        va_list args;
        va_start(args, mid);
        CallVoidMethodV(env, obj, mid, args);
        va_end(args);
    }

    template <typename R>
    static R CallNonvirtualMethodV(JNIEnv* env, jobject obj, jclass /*cls*/, jmethodID mid, va_list args) {
        return CallMethodV<R>(env, obj, mid, args);
    }

    static void CallNonvirtualVoidMethodV(JNIEnv* env, jobject obj, jclass /*cls*/, jmethodID mid, va_list args) {
        CallVoidMethodV(env, obj, mid, args);
    }

    template <typename R>
    static R CallNonvirtualMethodA(JNIEnv* env, jobject obj, jclass /*cls*/, jmethodID mid, const jvalue* args) {
        return CallMethodA<R>(env, obj, mid, args);
    }

    static void CallNonvirtualVoidMethodA(JNIEnv* env, jobject obj, jclass /*cls*/, jmethodID mid, const jvalue* args) {
        CallVoidMethodA(env, obj, mid, args);
    }

    template <typename R>
    static R CallStaticMethod(JNIEnv* env, jclass cls, jmethodID mid, ...) {
        va_list args;
        va_start(args, mid);
        const R ret = CallStaticMethodV<R>(env, cls, mid, args);
        va_end(args);
        return ret;
    }

    static void CallStaticVoidMethod(JNIEnv* env, jclass cls, jmethodID mid, ...) {
        va_list args;
        va_start(args, mid);
        CallStaticVoidMethodV(env, cls, mid, args);
        va_end(args);
    }

    template <typename R>
    static R CallStaticMethodV(JNIEnv* env, jclass cls, jmethodID mid, va_list args) {
        auto* rt = JniRuntime::FromEnv(env);
        if (rt == nullptr) {
            return ZeroReturn<R>();
        }
        return ExtractReturnValue<R>(rt->DispatchMethodVa("CallStaticMethod", cls, mid, args));
    }

    static void CallStaticVoidMethodV(JNIEnv* env, jclass cls, jmethodID mid, va_list args) {
        if (auto* rt = JniRuntime::FromEnv(env)) {
            rt->DispatchMethodVa("CallStaticVoidMethod", cls, mid, args);
        }
    }

    template <typename R>
    static R CallStaticMethodA(JNIEnv* env, jclass cls, jmethodID mid, const jvalue* args) {
        auto* rt = JniRuntime::FromEnv(env);
        if (rt == nullptr) {
            return ZeroReturn<R>();
        }
        return ExtractReturnValue<R>(rt->DispatchMethodArray("CallStaticMethodA", cls, mid, args));
    }

    static void CallStaticVoidMethodA(JNIEnv* env, jclass cls, jmethodID mid, const jvalue* args) {
        if (auto* rt = JniRuntime::FromEnv(env)) {
            rt->DispatchMethodArray("CallStaticVoidMethodA", cls, mid, args);
        }
    }

    template <typename T>
    static T GetField(JNIEnv* env, jobject obj, jfieldID fid) {
        auto* rt = JniRuntime::FromEnv(env);
        if (rt == nullptr) {
            return ZeroReturn<T>();
        }
        if (fid == nullptr) {
            rt->LogUnimplemented("GetField", "", "<null_fieldID>", "");
            return ZeroReturn<T>();
        }
        const auto* entry = reinterpret_cast<const FakeFieldEntry*>(fid);
        {
            std::lock_guard<std::mutex> lock(rt->mutex_);
            auto inst = rt->ResolveObject(obj);
            if (inst != nullptr) {
                if constexpr (std::is_same_v<T, jint>) {
                    if (inst->kind == FakeObjectKind::kFileDescriptor && entry->name == "descriptor") {
                        return static_cast<T>(inst->fd);
                    }
                }
                const auto slotKey = MakeInstanceFieldSlotKey(entry->name, entry->signature);
                if constexpr (std::is_same_v<T, jobject>) {
                    auto oit = inst->instanceObjectFields.find(slotKey);
                    if (oit != inst->instanceObjectFields.end()) {
                        return rt->AddLocalRefLocked(oit->second);
                    }
                } else {
                    auto fit = inst->instanceFields.find(slotKey);
                    if (fit != inst->instanceFields.end()) {
                        return ExtractFieldValue<T>(fit->second);
                    }
                }
            }
        }
        if (!entry->implemented) {
            rt->LogUnimplemented("GetField", entry->className, entry->name, entry->signature);
        }
        return ZeroReturn<T>();
    }

    template <typename T>
    static void SetField(JNIEnv* env, jobject obj, jfieldID fid, T val) {
        auto* rt = JniRuntime::FromEnv(env);
        if (rt == nullptr) {
            return;
        }
        if (fid == nullptr) {
            rt->LogUnimplemented("SetField", "", "<null_fieldID>", "");
            return;
        }
        auto* entry = reinterpret_cast<FakeFieldEntry*>(fid);
        std::lock_guard<std::mutex> lock(rt->mutex_);
        auto inst = rt->ResolveObject(obj);
        if (inst == nullptr) {
            return;
        }
        if constexpr (std::is_same_v<T, jint>) {
            if (inst->kind == FakeObjectKind::kFileDescriptor && entry->name == "descriptor") {
                inst->fd = static_cast<int>(val);
                return;
            }
        }
        const auto slotKey = MakeInstanceFieldSlotKey(entry->name, entry->signature);
        if constexpr (std::is_same_v<T, jobject>) {
            inst->instanceObjectFields[slotKey] = rt->ResolveObject(val);
        } else {
            inst->instanceFields[slotKey] = PackFieldValue<T>(val);
        }
    }

    template <typename T>
    static T GetStaticField(JNIEnv* env, jclass /*cls*/, jfieldID fid) {
        auto* rt = JniRuntime::FromEnv(env);
        if (rt == nullptr) {
            return ZeroReturn<T>();
        }
        if (fid == nullptr) {
            rt->LogUnimplemented("GetStaticField", "", "<null_fieldID>", "");
            return ZeroReturn<T>();
        }
        const auto* entry = reinterpret_cast<const FakeFieldEntry*>(fid);
        {
            std::lock_guard<std::mutex> lock(rt->mutex_);
            if (entry->implemented) {
                if constexpr (std::is_same_v<T, jobject>) {
                    return rt->AddLocalRefLocked(entry->staticObjectValue);
                } else {
                    return ExtractFieldValue<T>(entry->staticValue);
                }
            }
        }
        rt->LogUnimplemented("GetStaticField", entry->className, entry->name, entry->signature);
        return ZeroReturn<T>();
    }

    template <typename T>
    static void SetStaticField(JNIEnv* env, jclass /*cls*/, jfieldID fid, T val) {
        auto* rt = JniRuntime::FromEnv(env);
        if (rt == nullptr || fid == nullptr) {
            return;
        }
        auto* entry = reinterpret_cast<FakeFieldEntry*>(fid);
        std::lock_guard<std::mutex> lock(rt->mutex_);
        entry->implemented = true;
        if constexpr (std::is_same_v<T, jobject>) {
            entry->staticObjectValue = rt->ResolveObject(val);
        } else {
            entry->staticValue = PackFieldValue<T>(val);
        }
    }

    template <typename ArrayType, FakeObjectKind Kind>
    static ArrayType NewPrimitiveArray(JNIEnv* env, jsize len) {
        auto* rt = JniRuntime::FromEnv(env);
        if (rt == nullptr || len < 0) {
            return nullptr;
        }
        using Elem = typename PrimitiveArrayTraits<Kind>::Elem;
        auto obj = std::make_shared<FakeObject>();
        obj->kind = Kind;
        obj->className = "[";
        PrimitiveArrayTraits<Kind>::Vec(*obj).assign(static_cast<size_t>(len), Elem{});
        std::lock_guard<std::mutex> lock(rt->mutex_);
        return reinterpret_cast<ArrayType>(rt->AddLocalRefLocked(obj));
    }

    template <typename ArrayType, FakeObjectKind Kind>
    static typename PrimitiveArrayTraits<Kind>::Elem* GetPrimitiveArrayElements(
        JNIEnv* env,
        ArrayType array,
        jboolean* isCopy) {
        if (isCopy != nullptr) {
            *isCopy = JNI_FALSE;
        }
        auto* rt = JniRuntime::FromEnv(env);
        if (rt == nullptr || array == nullptr) {
            return nullptr;
        }
        std::lock_guard<std::mutex> lock(rt->mutex_);
        auto obj = rt->ResolveObject(array);
        if (obj == nullptr || obj->kind != Kind) {
            return nullptr;
        }
        return PrimitiveArrayTraits<Kind>::Vec(*obj).data();
    }

    template <typename ArrayType, FakeObjectKind Kind>
    static void ReleasePrimitiveArrayElements(
        JNIEnv* /*env*/,
        ArrayType /*array*/,
        typename PrimitiveArrayTraits<Kind>::Elem* /*elems*/,
        jint /*mode*/) {}

    template <typename ArrayType, FakeObjectKind Kind>
    static void GetPrimitiveArrayRegion(
        JNIEnv* env,
        ArrayType array,
        jsize start,
        jsize len,
        typename PrimitiveArrayTraits<Kind>::Elem* buf) {
        auto* rt = JniRuntime::FromEnv(env);
        if (rt == nullptr || array == nullptr || buf == nullptr || start < 0 || len <= 0) {
            return;
        }
        std::lock_guard<std::mutex> lock(rt->mutex_);
        auto obj = rt->ResolveObject(array);
        if (obj == nullptr || obj->kind != Kind) {
            return;
        }
        const auto& vec = PrimitiveArrayTraits<Kind>::Vec(*obj);
        if (static_cast<size_t>(start) + static_cast<size_t>(len) > vec.size()) {
            return;
        }
        std::memcpy(buf, vec.data() + start, static_cast<size_t>(len) * sizeof(vec[0]));
    }

    template <typename ArrayType, FakeObjectKind Kind>
    static void SetPrimitiveArrayRegion(
        JNIEnv* env,
        ArrayType array,
        jsize start,
        jsize len,
        const typename PrimitiveArrayTraits<Kind>::Elem* buf) {
        auto* rt = JniRuntime::FromEnv(env);
        if (rt == nullptr || array == nullptr || buf == nullptr || start < 0 || len <= 0) {
            return;
        }
        std::lock_guard<std::mutex> lock(rt->mutex_);
        auto obj = rt->ResolveObject(array);
        if (obj == nullptr || obj->kind != Kind || !IsValidPrimitiveArrayKind(Kind, sizeof(*buf))) {
            return;
        }
        auto& vec = PrimitiveArrayTraits<Kind>::Vec(*obj);
        if (static_cast<size_t>(start) + static_cast<size_t>(len) > vec.size()) {
            return;
        }
        std::memcpy(vec.data() + start, buf, static_cast<size_t>(len) * sizeof(vec[0]));
    }
};

const JNIInvokeInterface_* JniRuntime::BuildInvokeInterface() {
    static const JNIInvokeInterface_ kVmTable = {
        nullptr,
        nullptr,
        nullptr,
        &JniRuntime::VmDestroyJavaVM,
        &JniRuntime::VmAttachCurrentThread,
        &JniRuntime::VmDetachCurrentThread,
        &JniRuntime::VmGetEnv,
        &JniRuntime::VmAttachCurrentThreadAsDaemon,
    };
    return &kVmTable;
}

const JNINativeInterface_* JniRuntime::BuildNativeInterface() {
    static const JNINativeInterface_ kEnvTable = {
        nullptr, // reserved0
        nullptr, // reserved1
        nullptr, // reserved2
        nullptr, // reserved3

        &JniRuntime::EnvGetVersion,
        &JniRuntime::EnvDefineClass,
        &JniRuntime::EnvFindClass,
        &JniRuntime::EnvFromReflectedMethod,
        &JniRuntime::EnvFromReflectedField,
        &JniRuntime::EnvToReflectedMethod,
        &JniRuntime::EnvGetSuperclass,
        &JniRuntime::EnvIsAssignableFrom,
        &JniRuntime::EnvToReflectedField,

        &JniRuntime::EnvThrow,
        &JniRuntime::EnvThrowNew,
        &JniRuntime::EnvExceptionOccurred,
        &JniRuntime::EnvExceptionDescribe,
        &JniRuntime::EnvExceptionClear,
        &JniRuntime::EnvFatalError,

        &JniRuntime::EnvPushLocalFrame,
        &JniRuntime::EnvPopLocalFrame,
        &JniRuntime::EnvNewGlobalRef,
        &JniRuntime::EnvDeleteGlobalRef,
        &JniRuntime::EnvDeleteLocalRef,
        &JniRuntime::EnvIsSameObject,
        &JniRuntime::EnvNewLocalRef,
        &JniRuntime::EnvEnsureLocalCapacity,

        &JniRuntime::EnvAllocObject,
        &JniRuntime::EnvNewObject,
        &JniRuntime::EnvNewObjectV,
        &JniRuntime::EnvNewObjectA,

        &JniRuntime::EnvGetObjectClass,
        &JniRuntime::EnvIsInstanceOf,
        &JniRuntime::EnvGetMethodID,

        &JniTableOps::CallMethod<jobject>, &JniTableOps::CallMethodV<jobject>, &JniTableOps::CallMethodA<jobject>,
        &JniTableOps::CallMethod<jboolean>, &JniTableOps::CallMethodV<jboolean>, &JniTableOps::CallMethodA<jboolean>,
        &JniTableOps::CallMethod<jbyte>, &JniTableOps::CallMethodV<jbyte>, &JniTableOps::CallMethodA<jbyte>,
        &JniTableOps::CallMethod<jchar>, &JniTableOps::CallMethodV<jchar>, &JniTableOps::CallMethodA<jchar>,
        &JniTableOps::CallMethod<jshort>, &JniTableOps::CallMethodV<jshort>, &JniTableOps::CallMethodA<jshort>,
        &JniTableOps::CallMethod<jint>, &JniTableOps::CallMethodV<jint>, &JniTableOps::CallMethodA<jint>,
        &JniTableOps::CallMethod<jlong>, &JniTableOps::CallMethodV<jlong>, &JniTableOps::CallMethodA<jlong>,
        &JniTableOps::CallMethod<jfloat>, &JniTableOps::CallMethodV<jfloat>, &JniTableOps::CallMethodA<jfloat>,
        &JniTableOps::CallMethod<jdouble>, &JniTableOps::CallMethodV<jdouble>, &JniTableOps::CallMethodA<jdouble>,
        &JniTableOps::CallVoidMethod, &JniTableOps::CallVoidMethodV, &JniTableOps::CallVoidMethodA,

        &JniTableOps::CallNonvirtualMethod<jobject>, &JniTableOps::CallNonvirtualMethodV<jobject>, &JniTableOps::CallNonvirtualMethodA<jobject>,
        &JniTableOps::CallNonvirtualMethod<jboolean>, &JniTableOps::CallNonvirtualMethodV<jboolean>, &JniTableOps::CallNonvirtualMethodA<jboolean>,
        &JniTableOps::CallNonvirtualMethod<jbyte>, &JniTableOps::CallNonvirtualMethodV<jbyte>, &JniTableOps::CallNonvirtualMethodA<jbyte>,
        &JniTableOps::CallNonvirtualMethod<jchar>, &JniTableOps::CallNonvirtualMethodV<jchar>, &JniTableOps::CallNonvirtualMethodA<jchar>,
        &JniTableOps::CallNonvirtualMethod<jshort>, &JniTableOps::CallNonvirtualMethodV<jshort>, &JniTableOps::CallNonvirtualMethodA<jshort>,
        &JniTableOps::CallNonvirtualMethod<jint>, &JniTableOps::CallNonvirtualMethodV<jint>, &JniTableOps::CallNonvirtualMethodA<jint>,
        &JniTableOps::CallNonvirtualMethod<jlong>, &JniTableOps::CallNonvirtualMethodV<jlong>, &JniTableOps::CallNonvirtualMethodA<jlong>,
        &JniTableOps::CallNonvirtualMethod<jfloat>, &JniTableOps::CallNonvirtualMethodV<jfloat>, &JniTableOps::CallNonvirtualMethodA<jfloat>,
        &JniTableOps::CallNonvirtualMethod<jdouble>, &JniTableOps::CallNonvirtualMethodV<jdouble>, &JniTableOps::CallNonvirtualMethodA<jdouble>,
        &JniTableOps::CallNonvirtualVoidMethod, &JniTableOps::CallNonvirtualVoidMethodV, &JniTableOps::CallNonvirtualVoidMethodA,

        &JniRuntime::EnvGetFieldID,
        &JniTableOps::GetField<jobject>, &JniTableOps::GetField<jboolean>, &JniTableOps::GetField<jbyte>,
        &JniTableOps::GetField<jchar>, &JniTableOps::GetField<jshort>, &JniTableOps::GetField<jint>,
        &JniTableOps::GetField<jlong>, &JniTableOps::GetField<jfloat>, &JniTableOps::GetField<jdouble>,
        &JniTableOps::SetField<jobject>, &JniTableOps::SetField<jboolean>, &JniTableOps::SetField<jbyte>,
        &JniTableOps::SetField<jchar>, &JniTableOps::SetField<jshort>, &JniTableOps::SetField<jint>,
        &JniTableOps::SetField<jlong>, &JniTableOps::SetField<jfloat>, &JniTableOps::SetField<jdouble>,

        &JniRuntime::EnvGetStaticMethodID,
        &JniTableOps::CallStaticMethod<jobject>, &JniTableOps::CallStaticMethodV<jobject>, &JniTableOps::CallStaticMethodA<jobject>,
        &JniTableOps::CallStaticMethod<jboolean>, &JniTableOps::CallStaticMethodV<jboolean>, &JniTableOps::CallStaticMethodA<jboolean>,
        &JniTableOps::CallStaticMethod<jbyte>, &JniTableOps::CallStaticMethodV<jbyte>, &JniTableOps::CallStaticMethodA<jbyte>,
        &JniTableOps::CallStaticMethod<jchar>, &JniTableOps::CallStaticMethodV<jchar>, &JniTableOps::CallStaticMethodA<jchar>,
        &JniTableOps::CallStaticMethod<jshort>, &JniTableOps::CallStaticMethodV<jshort>, &JniTableOps::CallStaticMethodA<jshort>,
        &JniTableOps::CallStaticMethod<jint>, &JniTableOps::CallStaticMethodV<jint>, &JniTableOps::CallStaticMethodA<jint>,
        &JniTableOps::CallStaticMethod<jlong>, &JniTableOps::CallStaticMethodV<jlong>, &JniTableOps::CallStaticMethodA<jlong>,
        &JniTableOps::CallStaticMethod<jfloat>, &JniTableOps::CallStaticMethodV<jfloat>, &JniTableOps::CallStaticMethodA<jfloat>,
        &JniTableOps::CallStaticMethod<jdouble>, &JniTableOps::CallStaticMethodV<jdouble>, &JniTableOps::CallStaticMethodA<jdouble>,
        &JniTableOps::CallStaticVoidMethod, &JniTableOps::CallStaticVoidMethodV, &JniTableOps::CallStaticVoidMethodA,

        &JniRuntime::EnvGetStaticFieldID,
        &JniTableOps::GetStaticField<jobject>, &JniTableOps::GetStaticField<jboolean>, &JniTableOps::GetStaticField<jbyte>,
        &JniTableOps::GetStaticField<jchar>, &JniTableOps::GetStaticField<jshort>, &JniTableOps::GetStaticField<jint>,
        &JniTableOps::GetStaticField<jlong>, &JniTableOps::GetStaticField<jfloat>, &JniTableOps::GetStaticField<jdouble>,
        &JniTableOps::SetStaticField<jobject>, &JniTableOps::SetStaticField<jboolean>, &JniTableOps::SetStaticField<jbyte>,
        &JniTableOps::SetStaticField<jchar>, &JniTableOps::SetStaticField<jshort>, &JniTableOps::SetStaticField<jint>,
        &JniTableOps::SetStaticField<jlong>, &JniTableOps::SetStaticField<jfloat>, &JniTableOps::SetStaticField<jdouble>,

        &JniRuntime::EnvNewString,
        &JniRuntime::EnvGetStringLength,
        &JniRuntime::EnvGetStringChars,
        &JniRuntime::EnvReleaseStringChars,
        &JniRuntime::EnvNewStringUTF,
        &JniRuntime::EnvGetStringUTFLength,
        &JniRuntime::EnvGetStringUTFChars,
        &JniRuntime::EnvReleaseStringUTFChars,

        &JniRuntime::EnvGetArrayLength,
        &JniRuntime::EnvNewObjectArray,
        &JniRuntime::EnvGetObjectArrayElement,
        &JniRuntime::EnvSetObjectArrayElement,

        &JniTableOps::NewPrimitiveArray<jbooleanArray, FakeObjectKind::kBooleanArray>,
        &JniTableOps::NewPrimitiveArray<jbyteArray, FakeObjectKind::kByteArray>,
        &JniTableOps::NewPrimitiveArray<jcharArray, FakeObjectKind::kCharArray>,
        &JniTableOps::NewPrimitiveArray<jshortArray, FakeObjectKind::kShortArray>,
        &JniTableOps::NewPrimitiveArray<jintArray, FakeObjectKind::kIntArray>,
        &JniTableOps::NewPrimitiveArray<jlongArray, FakeObjectKind::kLongArray>,
        &JniTableOps::NewPrimitiveArray<jfloatArray, FakeObjectKind::kFloatArray>,
        &JniTableOps::NewPrimitiveArray<jdoubleArray, FakeObjectKind::kDoubleArray>,

        &JniTableOps::GetPrimitiveArrayElements<jbooleanArray, FakeObjectKind::kBooleanArray>,
        &JniTableOps::GetPrimitiveArrayElements<jbyteArray, FakeObjectKind::kByteArray>,
        &JniTableOps::GetPrimitiveArrayElements<jcharArray, FakeObjectKind::kCharArray>,
        &JniTableOps::GetPrimitiveArrayElements<jshortArray, FakeObjectKind::kShortArray>,
        &JniTableOps::GetPrimitiveArrayElements<jintArray, FakeObjectKind::kIntArray>,
        &JniTableOps::GetPrimitiveArrayElements<jlongArray, FakeObjectKind::kLongArray>,
        &JniTableOps::GetPrimitiveArrayElements<jfloatArray, FakeObjectKind::kFloatArray>,
        &JniTableOps::GetPrimitiveArrayElements<jdoubleArray, FakeObjectKind::kDoubleArray>,

        &JniTableOps::ReleasePrimitiveArrayElements<jbooleanArray, FakeObjectKind::kBooleanArray>,
        &JniTableOps::ReleasePrimitiveArrayElements<jbyteArray, FakeObjectKind::kByteArray>,
        &JniTableOps::ReleasePrimitiveArrayElements<jcharArray, FakeObjectKind::kCharArray>,
        &JniTableOps::ReleasePrimitiveArrayElements<jshortArray, FakeObjectKind::kShortArray>,
        &JniTableOps::ReleasePrimitiveArrayElements<jintArray, FakeObjectKind::kIntArray>,
        &JniTableOps::ReleasePrimitiveArrayElements<jlongArray, FakeObjectKind::kLongArray>,
        &JniTableOps::ReleasePrimitiveArrayElements<jfloatArray, FakeObjectKind::kFloatArray>,
        &JniTableOps::ReleasePrimitiveArrayElements<jdoubleArray, FakeObjectKind::kDoubleArray>,

        &JniTableOps::GetPrimitiveArrayRegion<jbooleanArray, FakeObjectKind::kBooleanArray>,
        &JniTableOps::GetPrimitiveArrayRegion<jbyteArray, FakeObjectKind::kByteArray>,
        &JniTableOps::GetPrimitiveArrayRegion<jcharArray, FakeObjectKind::kCharArray>,
        &JniTableOps::GetPrimitiveArrayRegion<jshortArray, FakeObjectKind::kShortArray>,
        &JniTableOps::GetPrimitiveArrayRegion<jintArray, FakeObjectKind::kIntArray>,
        &JniTableOps::GetPrimitiveArrayRegion<jlongArray, FakeObjectKind::kLongArray>,
        &JniTableOps::GetPrimitiveArrayRegion<jfloatArray, FakeObjectKind::kFloatArray>,
        &JniTableOps::GetPrimitiveArrayRegion<jdoubleArray, FakeObjectKind::kDoubleArray>,

        &JniTableOps::SetPrimitiveArrayRegion<jbooleanArray, FakeObjectKind::kBooleanArray>,
        &JniTableOps::SetPrimitiveArrayRegion<jbyteArray, FakeObjectKind::kByteArray>,
        &JniTableOps::SetPrimitiveArrayRegion<jcharArray, FakeObjectKind::kCharArray>,
        &JniTableOps::SetPrimitiveArrayRegion<jshortArray, FakeObjectKind::kShortArray>,
        &JniTableOps::SetPrimitiveArrayRegion<jintArray, FakeObjectKind::kIntArray>,
        &JniTableOps::SetPrimitiveArrayRegion<jlongArray, FakeObjectKind::kLongArray>,
        &JniTableOps::SetPrimitiveArrayRegion<jfloatArray, FakeObjectKind::kFloatArray>,
        &JniTableOps::SetPrimitiveArrayRegion<jdoubleArray, FakeObjectKind::kDoubleArray>,

        &JniRuntime::EnvRegisterNatives,
        &JniRuntime::EnvUnregisterNatives,
        &JniRuntime::EnvMonitorEnter,
        &JniRuntime::EnvMonitorExit,
        &JniRuntime::EnvGetJavaVM,

        &JniRuntime::EnvGetStringRegion,
        &JniRuntime::EnvGetStringUTFRegion,
        &JniRuntime::EnvGetPrimitiveArrayCritical,
        &JniRuntime::EnvReleasePrimitiveArrayCritical,
        &JniRuntime::EnvGetStringCritical,
        &JniRuntime::EnvReleaseStringCritical,

        &JniRuntime::EnvNewWeakGlobalRef,
        &JniRuntime::EnvDeleteWeakGlobalRef,
        &JniRuntime::EnvExceptionCheck,

        &JniRuntime::EnvNewDirectByteBuffer,
        &JniRuntime::EnvGetDirectBufferAddress,
        &JniRuntime::EnvGetDirectBufferCapacity,
        &JniRuntime::EnvGetObjectRefType,

        &JniRuntime::EnvGetModule,
        &JniRuntime::EnvIsVirtualThread,
        &JniRuntime::EnvGetStringUTFLengthAsLong,
    };
    return &kEnvTable;
}

} // namespace inotia4::bridge::jni_bridge
