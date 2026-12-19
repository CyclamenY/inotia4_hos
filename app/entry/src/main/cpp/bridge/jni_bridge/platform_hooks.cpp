#include "bridge/jni_bridge/platform_hooks.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <sstream>
#include <utility>

#include "bridge/jni_bridge/crypto_hash.h"
#include "bridge/jni_bridge/json_escape.h"

namespace inotia4::bridge::jni_bridge {
namespace {

constexpr uint32_t kAppPropMagic = 0x49345050U; // "I4PP"
constexpr int64_t kOfflineMaxMemoryBytes = 256LL * 1024LL * 1024LL;
constexpr int64_t kOfflineFreeMemoryBytes = 128LL * 1024LL * 1024LL;
constexpr int64_t kOfflineAllocMemoryBytes = 64LL * 1024LL * 1024LL;
constexpr int64_t kOfflineAvailMemoryBytes = 512LL * 1024LL * 1024LL;
constexpr jint kHttpOfflineError = -1;
constexpr jint kActiveNetworkOffline = 1; // Com2uS wrapper enum: 1 = disconnected/offline, 3 = WiFi.
constexpr jint kHubAuthOfflineError = -100; // Matches libgame.so auth() failure fallback.
constexpr jint kActiveUserCancelCode = 2;
constexpr jint kInAppOfflineErrType = 1;
constexpr jint kInAppOfflineErrCode = -1;

std::vector<uint8_t> ReadByteArray(JniRuntime& rt, jobject obj) {
    if (obj == nullptr) {
        return {};
    }
    auto* env = rt.Env();
    auto* arr = reinterpret_cast<jbyteArray>(obj);
    const jsize len = env->functions->GetArrayLength(env, arr);
    if (len <= 0) {
        return {};
    }
    std::vector<uint8_t> out(static_cast<size_t>(len));
    env->functions->GetByteArrayRegion(
        env, arr, 0, len, reinterpret_cast<jbyte*>(out.data()));
    return out;
}

jbyteArray MakeByteArray(JniRuntime& rt, const uint8_t* data, size_t len) {
    auto* env = rt.Env();
    jbyteArray arr = env->functions->NewByteArray(env, static_cast<jsize>(len));
    if (arr != nullptr && data != nullptr && len > 0) {
        env->functions->SetByteArrayRegion(
            env, arr, 0, static_cast<jsize>(len), reinterpret_cast<const jbyte*>(data));
    }
    return arr;
}

jvalue MakeIntResult(jint val) {
    jvalue v{};
    v.i = val;
    return v;
}

jvalue MakeLongResult(jlong val) {
    jvalue v{};
    v.j = val;
    return v;
}

jvalue MakeBoolResult(bool val) {
    jvalue v{};
    v.z = val ? JNI_TRUE : JNI_FALSE;
    return v;
}

struct ActiveUserBridgeState {
    std::mutex mutex;
    jlong activeUserCbPtr = 0;
};

void RegisterStaticStringGetter(
    JniRuntime& runtime,
    const char* className,
    const char* methodName,
    const char* signature,
    bool isStatic,
    std::string value) {
    runtime.RegisterMethodHandler(
        className,
        methodName,
        signature,
        isStatic,
        [valCopy = std::move(value)](JniRuntime& rt, jobject, const std::vector<jvalue>&) {
            jvalue out{};
            out.l = rt.Env()->functions->NewStringUTF(rt.Env(), valCopy.c_str());
            return out;
        });
}

void RegisterHexHashGetter(
    JniRuntime& runtime,
    const char* className,
    const char* methodName,
    const char* algorithm) {
    runtime.RegisterMethodHandler(
        className,
        methodName,
        "(Ljava/lang/String;)Ljava/lang/String;",
        true,
        [alg = std::string(algorithm)](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            jvalue out{};
            const std::string input =
                args.empty() ? "" : rt.GetStringUtf8(reinterpret_cast<jstring>(args[0].l));
            const std::string hex = ComputeHashHex(
                alg, reinterpret_cast<const uint8_t*>(input.data()), input.size());
            out.l = rt.Env()->functions->NewStringUTF(rt.Env(), hex.c_str());
            return out;
        });
}

} // namespace

AppPropertyStore::AppPropertyStore(std::string persistFilePath)
    : persistFilePath_(std::move(persistFilePath)) {
    std::lock_guard<std::mutex> lock(mutex_);
    LoadLocked();
}

std::optional<std::vector<uint8_t>> AppPropertyStore::Get(const std::vector<uint8_t>& key) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end()) {
        return std::nullopt;
    }
    return it->second;
}

void AppPropertyStore::Set(const std::vector<uint8_t>& key, std::vector<uint8_t> value) {
    std::lock_guard<std::mutex> lock(mutex_);
    entries_[key] = std::move(value);
    SaveLocked();
}

void AppPropertyStore::Remove(const std::vector<uint8_t>& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (entries_.erase(key) > 0) {
        SaveLocked();
    }
}

size_t AppPropertyStore::Size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_.size();
}

void AppPropertyStore::LoadLocked() {
    if (persistFilePath_.empty()) {
        return;
    }
    std::ifstream ifs(persistFilePath_, std::ios::binary);
    if (!ifs.is_open()) {
        return;
    }
    uint32_t magic = 0;
    uint32_t count = 0;
    ifs.read(reinterpret_cast<char*>(&magic), sizeof(magic));
    ifs.read(reinterpret_cast<char*>(&count), sizeof(count));
    if (!ifs || magic != kAppPropMagic || count > 4096) {
        return;
    }
    std::map<std::vector<uint8_t>, std::vector<uint8_t>> loaded;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t kLen = 0;
        uint32_t vLen = 0;
        ifs.read(reinterpret_cast<char*>(&kLen), sizeof(kLen));
        ifs.read(reinterpret_cast<char*>(&vLen), sizeof(vLen));
        if (!ifs || kLen > 65536 || vLen > 1048576) {
            return;
        }
        std::vector<uint8_t> key(kLen);
        std::vector<uint8_t> val(vLen);
        if (kLen > 0) ifs.read(reinterpret_cast<char*>(key.data()), kLen);
        if (vLen > 0) ifs.read(reinterpret_cast<char*>(val.data()), vLen);
        if (!ifs) {
            return;
        }
        loaded.emplace(std::move(key), std::move(val));
    }
    entries_ = std::move(loaded);
}

void AppPropertyStore::SaveLocked() const {
    if (persistFilePath_.empty()) {
        return;
    }
    std::ofstream ofs(persistFilePath_, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        return;
    }
    const uint32_t count = static_cast<uint32_t>(entries_.size());
    ofs.write(reinterpret_cast<const char*>(&kAppPropMagic), sizeof(kAppPropMagic));
    ofs.write(reinterpret_cast<const char*>(&count), sizeof(count));
    for (const auto& kv : entries_) {
        const uint32_t kLen = static_cast<uint32_t>(kv.first.size());
        const uint32_t vLen = static_cast<uint32_t>(kv.second.size());
        ofs.write(reinterpret_cast<const char*>(&kLen), sizeof(kLen));
        ofs.write(reinterpret_cast<const char*>(&vLen), sizeof(vLen));
        if (kLen > 0) ofs.write(reinterpret_cast<const char*>(kv.first.data()), kLen);
        if (vLen > 0) ofs.write(reinterpret_cast<const char*>(kv.second.data()), vLen);
    }
}

ExitPromptBridge::ExitPromptBridge(WakeupCallback onWakeup)
    : onWakeup_(std::move(onWakeup)) {}

void ExitPromptBridge::SetWakeupCallback(WakeupCallback onWakeup) {
    std::lock_guard<std::mutex> lock(mutex_);
    onWakeup_ = std::move(onWakeup);
}

void ExitPromptBridge::NotifyWakeup() const {
    WakeupCallback cb;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cb = onWakeup_;
    }
    if (cb) {
        cb();
    }
}

void ExitPromptBridge::Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    activePrompt_ = ExitPromptSnapshot{};
    pendingNativeExitCb_ = false;
}

void ExitPromptBridge::OpenExitPopup(
    std::string title,
    std::string message,
    std::string buttonLabels) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        activePrompt_.active = true;
        activePrompt_.requestId = nextRequestId_++;
        activePrompt_.title = std::move(title);
        activePrompt_.message = std::move(message);
        activePrompt_.buttonLabels = std::move(buttonLabels);
    }
    NotifyWakeup();
}

void ExitPromptBridge::RequestExitApplication() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        activePrompt_.active = false;
        activePrompt_.exitRequested = true;
        pendingNativeExitCb_ = false;
    }
    NotifyWakeup();
}

ExitPromptSnapshot ExitPromptBridge::CurrentPrompt() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return activePrompt_;
}

bool ExitPromptBridge::SubmitResult(uint64_t requestId, bool confirmed) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!activePrompt_.active || activePrompt_.requestId != requestId) {
            return false;
        }
        activePrompt_.active = false;
        if (confirmed) {
            pendingNativeExitCb_ = true;
        }
    }
    NotifyWakeup();
    return true;
}

size_t ExitPromptBridge::DrainPendingCallbacks(
    JniRuntime& runtime,
    const GameJniEntrypoints& entrypoints) {
    bool runExitCb = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!pendingNativeExitCb_) {
            return 0;
        }
        pendingNativeExitCb_ = false;
        runExitCb = true;
    }
    if (runExitCb) {
        runtime.EmitLog(JniLogLevel::kInfo, "ExitPromptBridge: dispatch WrapperUserDefined.nativeExitCB");
        entrypoints.WrapperUserDefinedNativeExitCB(runtime);
    }
    return 1;
}

size_t ExitPromptBridge::PendingCallbackCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pendingNativeExitCb_ ? 1u : 0u;
}

std::string ExitPromptBridge::FormatPromptSnapshotJson(const ExitPromptSnapshot& snapshot) {
    std::ostringstream oss;
    oss << "{\"active\":" << (snapshot.active ? "true" : "false")
        << ",\"requestId\":" << snapshot.requestId
        << ",\"exitRequested\":" << (snapshot.exitRequested ? "true" : "false")
        << ",\"title\":\"";
    AppendJsonEscaped(oss, snapshot.title);
    oss << "\",\"message\":\"";
    AppendJsonEscaped(oss, snapshot.message);
    oss << "\",\"buttonLabels\":\"";
    AppendJsonEscaped(oss, snapshot.buttonLabels);
    oss << "\"}";
    return oss.str();
}

void RegisterPlatformJniHooks(JniRuntime& runtime, PlatformJniCallbacks callbacks) {
    if (!callbacks.appProperties) {
        std::string propPath;
        if (callbacks.resourceRegistry) {
            callbacks.resourceRegistry->Resolver().EnsureUserPackageDir();
            propPath = callbacks.resourceRegistry->Resolver().UserPackageDir() + "/app_properties.bin";
        }
        callbacks.appProperties = std::make_shared<AppPropertyStore>(std::move(propPath));
    }

    if (!callbacks.xmlStrings) {
        std::vector<std::string> xmlSearchDirs;
        if (callbacks.resourceRegistry) {
            const std::string& filesDir = callbacks.resourceRegistry->Resolver().Config().filesDir;
            if (!filesDir.empty()) {
                xmlSearchDirs.push_back(filesDir + "/res/xml");
                xmlSearchDirs.push_back(filesDir + "/xml");
                xmlSearchDirs.push_back(filesDir + "/assets/res/xml");
                xmlSearchDirs.push_back(filesDir);
            }
        }
        callbacks.xmlStrings = std::make_shared<XmlStringStore>(std::move(xmlSearchDirs));
    }

    auto onRequestRender = std::move(callbacks.onRequestRender);
    auto symbolLookup = std::move(callbacks.symbolLookup);
    auto registry = std::move(callbacks.resourceRegistry);
    auto propStore = std::move(callbacks.appProperties);
    auto xmlStore = std::move(callbacks.xmlStrings);
    auto exitPrompt = std::move(callbacks.exitPrompt);
    auto activeUserState = std::make_shared<ActiveUserBridgeState>();

    // --- CGameManager & CWrapperData ---
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/game/CGameManager",
        "requestRender",
        "()V",
        false,
        [onRequestRender](JniRuntime&, jobject, const std::vector<jvalue>&) {
            if (onRequestRender) {
                onRequestRender();
            }
            return jvalue{};
        });

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/kernel/CWrapperData",
        "setDataFromNative",
        "(Ljava/lang/String;Ljava/lang/String;IIZZZIIILjava/lang/String;Ljava/lang/String;ZIIZI)V",
        false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) {
            return jvalue{};
        });

    // --- CUtility (AppProperty store + safe exit stubs) ---
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/utility/CUtility",
        "getAppProperty",
        "([B)[B",
        false,
        [propStore](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            jvalue out{};
            if (args.empty() || args[0].l == nullptr) {
                return out;
            }
            const std::vector<uint8_t> key = ReadByteArray(rt, args[0].l);
            const auto val = propStore->Get(key);
            if (!val.has_value()) {
                return out;
            }
            out.l = MakeByteArray(rt, val->data(), val->size());
            return out;
        });

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/utility/CUtility",
        "setAppProperty",
        "([B[B)V",
        false,
        [propStore](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            if (args.size() >= 2 && args[0].l != nullptr && args[1].l != nullptr) {
                propStore->Set(ReadByteArray(rt, args[0].l), ReadByteArray(rt, args[1].l));
            }
            return jvalue{};
        });

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/utility/CUtility",
        "removeAppProperty",
        "([B)V",
        false,
        [propStore](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            if (!args.empty() && args[0].l != nullptr) {
                propStore->Remove(ReadByteArray(rt, args[0].l));
            }
            return jvalue{};
        });

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/utility/CUtility",
        "showDialogAndExit",
        "(I)V",
        false,
        [](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            const jint type = args.empty() ? 0 : args[0].i;
            std::ostringstream oss;
            oss << "[CUtility] Suppressed showDialogAndExit(type=" << type << ")";
            rt.EmitLog(JniLogLevel::kWarn, oss.str());
            return jvalue{};
        });

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/utility/CUtility",
        "showDialogAndExit",
        "(Ljava/lang/String;Ljava/lang/String;)V",
        false,
        [](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            const std::string title = args.size() >= 1 ? rt.GetStringUtf8(reinterpret_cast<jstring>(args[0].l)) : "";
            const std::string msg = args.size() >= 2 ? rt.GetStringUtf8(reinterpret_cast<jstring>(args[1].l)) : "";
            std::ostringstream oss;
            oss << "[CUtility] Suppressed showDialogAndExit(title=" << title << ", msg=" << msg << ")";
            rt.EmitLog(JniLogLevel::kWarn, oss.str());
            return jvalue{};
        });

    // --- CCommonAPI (Hash + offline network/device helpers) ---
    auto handleGenerateHash = [](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
        jvalue out{};
        if (args.size() < 2 || args[0].l == nullptr || args[1].l == nullptr) {
            return out;
        }
        const std::vector<uint8_t> input = ReadByteArray(rt, args[0].l);
        const std::string alg = rt.GetStringUtf8(reinterpret_cast<jstring>(args[1].l));
        const std::vector<uint8_t> digest = ComputeHash(alg, input.data(), input.size());
        if (!digest.empty()) {
            out.l = MakeByteArray(rt, digest.data(), digest.size());
        }
        return out;
    };
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/common/CCommonAPI",
        "generateHash",
        "([BLjava/lang/String;)[B",
        true,
        handleGenerateHash);
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined",
        "getHash",
        "([BLjava/lang/String;)[B",
        true,
        handleGenerateHash);

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/common/CCommonAPI",
        "generateHashtoHexString",
        "([BLjava/lang/String;)Ljava/lang/String;",
        true,
        [](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            jvalue out{};
            if (args.size() < 2 || args[0].l == nullptr || args[1].l == nullptr) {
                return out;
            }
            const std::vector<uint8_t> input = ReadByteArray(rt, args[0].l);
            const std::string alg = rt.GetStringUtf8(reinterpret_cast<jstring>(args[1].l));
            const std::string hex = ComputeHashHex(alg, input.data(), input.size());
            out.l = rt.Env()->functions->NewStringUTF(rt.Env(), hex.c_str());
            return out;
        });

    // Com2uS CCommonAPI.getActiveNetwork() returns 1 when offline (3 = WiFi). Returning 1 routes all
    // NetworkStore_Enter shop/feature buttons and Hub/Mercury/cloud-save entries into their built-in
    // offline path (popup ID 78) instead of entering NetworkStore with state stuck at 3.
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/common/CCommonAPI", "getActiveNetwork", "()I", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(kActiveNetworkOffline); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/common/CCommonAPI", "getMacAddress", "()Ljava/lang/String;", true,
        [](JniRuntime& rt, jobject, const std::vector<jvalue>&) {
            jvalue out{};
            out.l = rt.Env()->functions->NewStringUTF(rt.Env(), "02:00:00:00:00:00");
            return out;
        });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/common/CCommonAPI", "getNonModifiedMacAddress", "()Ljava/lang/String;", true,
        [](JniRuntime& rt, jobject, const std::vector<jvalue>&) {
            jvalue out{};
            out.l = rt.Env()->functions->NewStringUTF(rt.Env(), "02:00:00:00:00:00");
            return out;
        });

    // --- WrapperUserDefined & CFunction memory / indicator / device stubs ---
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "getMaxMemory", "()J", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeLongResult(kOfflineMaxMemoryBytes); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "getTotalMemory", "()J", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeLongResult(kOfflineMaxMemoryBytes); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "getFreeMemory", "()J", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeLongResult(kOfflineFreeMemoryBytes); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "getAllocMemory", "()J", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeLongResult(kOfflineAllocMemoryBytes); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "getNativeMaxMemory", "()J", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeLongResult(kOfflineMaxMemoryBytes); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "getNativeTotalMemory", "()J", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeLongResult(kOfflineMaxMemoryBytes); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "getNativeFreeMemory", "()J", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeLongResult(kOfflineFreeMemoryBytes); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "getNativeAllocMemory", "()J", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeLongResult(kOfflineAllocMemoryBytes); });

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "ActivityIndicatorOpen", "()V", true,
        [](JniRuntime& rt, jobject, const std::vector<jvalue>&) {
            rt.EmitLog(JniLogLevel::kInfo, "[UI] ActivityIndicatorOpen");
            return jvalue{};
        });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "ActivityIndicatorClose", "()V", true,
        [](JniRuntime& rt, jobject, const std::vector<jvalue>&) {
            rt.EmitLog(JniLogLevel::kInfo, "[UI] ActivityIndicatorClose");
            return jvalue{};
        });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "ProgressDialogShow", "(I)V", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return jvalue{}; });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "ProgressDialogDismiss", "()V", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return jvalue{}; });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "AndroidPopupOpen", "(Ljava/lang/String;Ljava/lang/String;I)V", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return jvalue{}; });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "ExitPopup", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V", true,
        [exitPrompt](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            const std::string title =
                args.size() >= 1 && args[0].l != nullptr
                    ? rt.GetStringUtf8(reinterpret_cast<jstring>(args[0].l))
                    : "";
            const std::string message =
                args.size() >= 2 && args[1].l != nullptr
                    ? rt.GetStringUtf8(reinterpret_cast<jstring>(args[1].l))
                    : "";
            const std::string buttons =
                args.size() >= 3 && args[2].l != nullptr
                    ? rt.GetStringUtf8(reinterpret_cast<jstring>(args[2].l))
                    : "";
            std::ostringstream oss;
            oss << "[WrapperUserDefined] ExitPopup(title=" << title
                << ", msg=" << message << ", buttons=" << buttons << ")";
            rt.EmitLog(JniLogLevel::kInfo, oss.str());
            if (exitPrompt != nullptr) {
                exitPrompt->OpenExitPopup(title, message, buttons);
            }
            return jvalue{};
        });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "alertPopup", "([B[B)V", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return jvalue{}; });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "GotoURL", "(Ljava/lang/String;)V", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return jvalue{}; });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "GotoPLUS", "(I)V", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return jvalue{}; });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "GotoMoreGames", "()V", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return jvalue{}; });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "IsGooglePlayGamesPC", "()Z", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeBoolResult(false); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "UnlockAchievement", "(Ljava/lang/String;)V", true,
        [](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            const std::string id =
                args.empty() ? "" : rt.GetStringUtf8(reinterpret_cast<jstring>(args[0].l));
            rt.EmitLog(JniLogLevel::kInfo, "[WrapperUserDefined] UnlockAchievement(" + id + ")");
            return jvalue{};
        });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "IncrementAchievement", "(Ljava/lang/String;I)V", true,
        [](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            const std::string id =
                args.empty() ? "" : rt.GetStringUtf8(reinterpret_cast<jstring>(args[0].l));
            const jint steps = args.size() >= 2 ? args[1].i : 0;
            std::ostringstream oss;
            oss << "[WrapperUserDefined] IncrementAchievement(" << id << ", " << steps << ")";
            rt.EmitLog(JniLogLevel::kInfo, oss.str());
            return jvalue{};
        });
    for (const auto& entry : std::vector<std::pair<const char*, const char*>>{
             {"ShowAchievements", "()V"},
             {"SubmitLeaderboardScore", "(Ljava/lang/String;J)V"},
             {"ShowLeaderboard", "(Ljava/lang/String;)V"},
             {"ShowAllLeaderboards", "()V"},
         }) {
        runtime.RegisterMethodHandler(
            "com/com2us/wrapper/WrapperUserDefined", entry.first, entry.second, true,
            [](JniRuntime&, jobject, const std::vector<jvalue>&) { return jvalue{}; });
    }
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined", "GetPackageName", "()Ljava/lang/Object;", true,
        [registry](JniRuntime& rt, jobject, const std::vector<jvalue>&) {
            jvalue out{};
            const std::string pkg = registry ? registry->Resolver().Config().packageName : "com.cyclameny.inotia4";
            out.l = rt.Env()->functions->NewStringUTF(rt.Env(), pkg.c_str());
            return out;
        });
    RegisterStaticStringGetter(
        runtime, "com/com2us/wrapper/WrapperUserDefined", "GetSerialno", "()Ljava/lang/Object;", true, "HARMONYOS0001");
    RegisterHexHashGetter(runtime, "com/com2us/wrapper/WrapperUserDefined", "CC_MD5", "MD5");
    RegisterHexHashGetter(runtime, "com/com2us/wrapper/WrapperUserDefined", "GetSHA256Hash", "SHA-256");

    auto lookupXmlBytes = [xmlStore](JniRuntime& rt, const std::vector<jvalue>& args, bool withLang) {
        jvalue out{};
        if (args.size() < (withLang ? 3u : 2u) || args[0].l == nullptr || args[1].l == nullptr) {
            return out;
        }
        const std::string xmlName = rt.GetStringUtf8(reinterpret_cast<jstring>(args[0].l));
        const std::string key = rt.GetStringUtf8(reinterpret_cast<jstring>(args[1].l));
        const int32_t lang = withLang ? args[2].i : 0;
        const auto found = xmlStore->Lookup(xmlName, key, lang);
        if (!found.has_value()) {
            std::ostringstream oss;
            oss << "[XmlStringStore] Missing entry xml=" << xmlName
                << " key=" << key << " lang=" << lang;
            rt.EmitLog(JniLogLevel::kWarn, oss.str());
            return out;
        }
        out.l = MakeByteArray(
            rt, reinterpret_cast<const uint8_t*>(found->data()), found->size());
        return out;
    };
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined",
        "GetStringFromXml",
        "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/Object;",
        true,
        [lookupXmlBytes](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            return lookupXmlBytes(rt, args, false);
        });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/WrapperUserDefined",
        "GetStringFromXmlEx",
        "(Ljava/lang/String;Ljava/lang/String;I)Ljava/lang/Object;",
        true,
        [lookupXmlBytes](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            return lookupXmlBytes(rt, args, true);
        });

    auto handleExitApplication =
        [exitPrompt, onRequestRender](JniRuntime& rt, jobject, const std::vector<jvalue>&) {
            rt.EmitLog(JniLogLevel::kInfo, "[Exit] onExitApplication()");
            if (exitPrompt != nullptr) {
                exitPrompt->RequestExitApplication();
            }
            if (onRequestRender) {
                onRequestRender();
            }
            return jvalue{};
        };
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/kernel/CWrapperKernel", "onExitApplication", "()V", true,
        handleExitApplication);
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/function/CFunction", "onExitApplication", "()V", true,
        handleExitApplication);
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/function/CFunction", "getNativeAvailableMemory", "()J", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeLongResult(kOfflineAvailMemoryBytes); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/function/CFunction", "getActiveAirplaneMode", "()Z", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeBoolResult(false); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/function/CFunction", "getRoaming", "()Z", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeBoolResult(false); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/function/CFunction", "isActiveUsim", "()Z", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeBoolResult(false); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/function/CFunction", "startVibrate", "(J)V", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return jvalue{}; });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/function/CFunction", "stopVibrate", "()V", true,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return jvalue{}; });
    RegisterStaticStringGetter(
        runtime, "com/com2us/wrapper/function/CFunction", "getDeviceId", "(Ljava/lang/String;)Ljava/lang/String;", true, "HARMONYOS-INOTIA4");
    RegisterStaticStringGetter(
        runtime, "com/com2us/wrapper/function/CFunction", "getDeviceId", "()Ljava/lang/String;", true, "HARMONYOS-INOTIA4");
    RegisterStaticStringGetter(
        runtime, "com/com2us/wrapper/function/CFunction", "getPhoneNumber", "(Ljava/lang/String;)Ljava/lang/String;", true, "00000000000");
    RegisterStaticStringGetter(
        runtime, "com/com2us/wrapper/function/CFunction", "getPhoneNumber", "()Ljava/lang/String;", true, "00000000000");
    RegisterStaticStringGetter(
        runtime, "com/com2us/wrapper/function/CFunction", "getMIN", "(Ljava/lang/String;)Ljava/lang/String;", true, "00000000000");
    RegisterStaticStringGetter(
        runtime, "com/com2us/wrapper/function/CFunction", "getCom2usUniqueId", "()Ljava/lang/String;", true, "0000000000000000");

    // --- CHttpManager (Offline fail-fast: netHttpOpenEx returns -1) ---
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/network/CHttpManager",
        "netHttpOpenEx",
        "(Ljava/lang/String;)I",
        false,
        [](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            const std::string url = args.empty() ? "" : rt.GetStringUtf8(reinterpret_cast<jstring>(args[0].l));
            std::ostringstream oss;
            oss << "[CHttpManager] Offline bypass netHttpOpenEx(url=" << url << ") -> -1";
            rt.EmitLog(JniLogLevel::kInfo, oss.str());
            return MakeIntResult(kHttpOfflineError);
        });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/network/CHttpManager", "netHttpIsContains", "(I)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(0); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/network/CHttpManager", "netHttpConnectEx", "(I)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(-1); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/network/CHttpManager", "netHttpCloseEx", "(I)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(0); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/network/CHttpManager", "netHttpSetRequestMethodEx", "(ILjava/lang/String;Ljava/lang/String;)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(-1); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/network/CHttpManager", "netHttpGetRequestMethodEx", "(I[BI)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(-1); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/network/CHttpManager", "netHttpSetRequestPropertyEx", "(ILjava/lang/String;Ljava/lang/String;)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(-1); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/network/CHttpManager", "netHttpGetRequestPropertyEx", "(ILjava/lang/String;[BI)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(-1); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/network/CHttpManager", "netHttpGetResponseCodeEx", "(I)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(-1); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/network/CHttpManager", "netHttpGetResponseMessageEx", "(I[BI)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(-1); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/network/CHttpManager", "netHttpGetHeaderFieldEx", "(ILjava/lang/String;[BI)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(-1); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/network/CHttpManager", "netHttpGetLengthEx", "(I)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(-1); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/network/CHttpManager", "netHttpGetTypeEx", "(I[BI)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(-1); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/network/CHttpManager", "netHttpGetEncodingEx", "(I[BI)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(-1); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/network/CHttpManager", "netHttpGetResponseBody", "(I[BI)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(-1); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/network/CHttpManager", "netHttpGetResponseBodyLength", "(I)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(-1); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/network/CHttpManager", "netHttpSetProperty", "(II)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(0); });
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/network/CHttpManager", "netHttpGetProperty", "(I)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(0); });

    // --- ActiveUser (Offline bypass + notifier completion) ---
    constexpr const char* kActiveUserCls = "com/com2us/module/activeuser/ActiveUser";
    runtime.RegisterMethodHandler(
        kActiveUserCls, "setJNIUserAgreeNotifier", "(J)V", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return jvalue{}; });
    runtime.RegisterMethodHandler(
        kActiveUserCls, "setJNIActiveUserNotifier", "(J)V", false,
        [activeUserState](JniRuntime&, jobject, const std::vector<jvalue>& args) {
            if (!args.empty()) {
                std::lock_guard<std::mutex> lock(activeUserState->mutex);
                activeUserState->activeUserCbPtr = args[0].j;
            }
            return jvalue{};
        });

    auto handleActiveUserStart = [activeUserState, symbolLookup](
        JniRuntime& rt, jobject thiz, const std::vector<jvalue>&) {
        jlong cbPtr = 0;
        {
            std::lock_guard<std::mutex> lock(activeUserState->mutex);
            cbPtr = activeUserState->activeUserCbPtr;
        }
        rt.EmitLog(JniLogLevel::kInfo, "[ActiveUser] Offline start() -> invoking ActiveUserCallback(2)");
        if (cbPtr != 0 && symbolLookup) {
            if (void* sym = symbolLookup("Java_com_com2us_module_activeuser_ActiveUser_jniActiveUserNotifier")) {
                using NotifierFn = void (*)(JNIEnv*, jobject, jlong, jint);
                // Result code 2 calls CloseActivity() and returns cleanly without online Hub flow or error popup.
                reinterpret_cast<NotifierFn>(sym)(rt.Env(), thiz, cbPtr, kActiveUserCancelCode);
            }
        }
        return jvalue{};
    };
    runtime.RegisterMethodHandler(kActiveUserCls, "start", "()V", false, handleActiveUserStart);
    runtime.RegisterMethodHandler(
        kActiveUserCls, "start", "(Lcom/com2us/module/manager/ModuleManager$SERVER_STATE;)V",
        false, handleActiveUserStart);
    runtime.RegisterMethodHandler(
        kActiveUserCls, "start", "(Lcom/com2us/module/manager/ModuleManager$SERVER_STATE;Z)V",
        false, handleActiveUserStart);

    for (const auto& entry : std::vector<std::pair<const char*, const char*>>{
             {"setLogged", "(Z)V"},
             {"setModuleOrientation", "(I)V"},
             {"setServerId", "(Ljava/lang/String;)V"},
             {"setGameLanguage", "(Ljava/lang/String;)V"},
             {"setEnableRequestStoragePermission", "()V"},
             {"setNetworkTimeoutSeconds", "(I)V"},
             {"setIsShowPermissionView", "(Z)V"},
             {"setChannel", "(Ljava/lang/String;)V"},
             {"setUseHercules", "(Z)V"},
             {"setUseGoogleCredentialSignIn", "(Z)V"},
             {"setAnalyticsLogSettings", "(III)V"},
             {"setAuthV1Agreement", "(I)V"},
             {"updateServerId", "(Ljava/lang/String;)V"},
             {"updateGameLanguage", "(Ljava/lang/String;)V"},
             {"sendFunnelsLogs", "(Ljava/lang/String;Ljava/lang/String;)V"},
             {"showUserAgreeTerms", "()V"},
             {"showUserAgreeTerms", "(Ljava/lang/String;)V"},
             {"jniShowNoticePopup", "(J)V"},
             {"jniGetNoticePopupInfo", "(J)V"},
             {"jniRequestPermissionViewData", "(J)V"},
             {"jniRequestUserPermissions", "(Ljava/lang/String;J)V"},
             {"jniGetAgeRange", "(J)V"},
             {"jniGetAgeRangeEx", "(J)V"},
             {"jniShowAgeRangeUpdatePermission", "(Ljava/lang/String;J)V"},
             {"jniShowAgeRangeUpdatePermissionEx", "(Ljava/lang/String;J)V"},
         }) {
        runtime.RegisterMethodHandler(
            kActiveUserCls, entry.first, entry.second, false,
            [](JniRuntime&, jobject, const std::vector<jvalue>&) { return jvalue{}; });
    }

    RegisterStaticStringGetter(runtime, kActiveUserCls, "getVersion", "()Ljava/lang/String;", false, "1.0.0");
    RegisterStaticStringGetter(runtime, kActiveUserCls, "getDID", "()Ljava/lang/String;", false, "0000000000000000");
    RegisterStaticStringGetter(runtime, kActiveUserCls, "getHiveCountry", "()Ljava/lang/String;", false, "CN");
    RegisterStaticStringGetter(runtime, kActiveUserCls, "getChannel", "()Ljava/lang/String;", false, "NONE");

    runtime.RegisterMethodHandler(
        kActiveUserCls, "getLegalGuardianConsentAgree", "()I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(1); });
    runtime.RegisterMethodHandler(
        kActiveUserCls, "getUseGoogleCredentialSignIn", "()I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(0); });
    runtime.RegisterMethodHandler(
        kActiveUserCls, "sendAnalyticsLog", "(Ljava/lang/String;)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(0); });
    runtime.RegisterMethodHandler(
        kActiveUserCls, "setEmergencyModeWithUid", "(Ljava/lang/String;)I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(0); });

    // --- InAppV4 (Offline fail-fast for IAP marketConnect & harmless getters/setters) ---
    constexpr const char* kInAppV4Cls = "com/com2us/module/inappv4/InAppV4";
    runtime.RegisterMethodHandler(
        kInAppV4Cls, "marketConnect", "(J)V", false,
        [symbolLookup](JniRuntime& rt, jobject thiz, const std::vector<jvalue>& args) {
            const jlong cbPtr = args.empty() ? 0 : args[0].j;
            rt.EmitLog(
                JniLogLevel::kInfo,
                "[InAppV4] Offline marketConnect() -> invoking csMarketListCB(errType=1, errCode=-1)");
            if (cbPtr != 0 && symbolLookup) {
                if (void* sym = symbolLookup("Java_com_com2us_module_inappv4_InAppV4_csMarketListCB")) {
                    using MarketListCbFn =
                        void (*)(JNIEnv*, jobject, jlong, jint, jint, jstring, jobject);
                    auto* env = rt.Env();
                    jstring errMsg = env->functions->NewStringUTF(env, "Offline");
                    // Native InAppV4MarketListCB closes the wait overlay (CloseActivity + UI_SetPopupProcessInfo(3, 0))
                    // and resets NetworkStore_SetState(0) when errType != 0.
                    reinterpret_cast<MarketListCbFn>(sym)(
                        env, thiz, cbPtr, kInAppOfflineErrType, kInAppOfflineErrCode, errMsg, nullptr);
                    if (errMsg != nullptr) {
                        env->functions->DeleteLocalRef(env, errMsg);
                    }
                }
            }
            return jvalue{};
        });
    runtime.RegisterMethodHandler(
        kInAppV4Cls, "setIapV4LifecycleListener", "(J)V", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return jvalue{}; });
    runtime.RegisterMethodHandler(
        kInAppV4Cls, "setMarketSelection", "(I)V", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return jvalue{}; });
    runtime.RegisterMethodHandler(
        kInAppV4Cls, "getSelectedMarket", "()I", false,
        [](JniRuntime&, jobject, const std::vector<jvalue>&) { return MakeIntResult(0); });
    RegisterStaticStringGetter(
        runtime, kInAppV4Cls, "getAccountUuid", "()Ljava/lang/String;", false, "");
    RegisterStaticStringGetter(
        runtime, kInAppV4Cls, "getVersion", "()Ljava/lang/String;", true, "4.0.0");

    // --- HubBridge (Offline fail-fast fallback for auth() paths that bypass network check) ---
    runtime.RegisterMethodHandler(
        "com/com2us/peppermint/HubBridge",
        "auth",
        "(JJ)I",
        true,
        [](JniRuntime& rt, jobject, const std::vector<jvalue>&) {
            rt.EmitLog(JniLogLevel::kInfo, "[HubBridge] Offline bypass auth() -> -100");
            return MakeIntResult(kHubAuthOfflineError);
        });

    // --- CSoundManager (contract routing to SoundManagerRouter + sandbox path resolution) ---
    std::shared_ptr<audio::SoundManagerRouter> soundRouter = std::move(callbacks.soundRouter);
    if (soundRouter == nullptr) {
        audio::AssetPathResolverFn pathResolver;
        if (registry != nullptr) {
            pathResolver = [registry](std::string_view virtualPath) {
                return registry->Resolver().ResolveAssetPath(virtualPath);
            };
        }
        soundRouter = std::make_shared<audio::SoundManagerRouter>(
            callbacks.audioBackend, std::move(pathResolver));
    }

    constexpr const char* kSoundManagerCls = "com/com2us/wrapper/media/CSoundManager";
    runtime.RegisterMethodHandler(
        kSoundManagerCls, "soundCreate", "(Ljava/lang/String;Z)I", false,
        [soundRouter](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            if (args.size() < 2 || args[0].l == nullptr) {
                return MakeIntResult(-1);
            }
            const std::string virtualPath = rt.GetStringUtf8(reinterpret_cast<jstring>(args[0].l));
            const bool isBgm = (args[1].z != JNI_FALSE);
            const int32_t handle = soundRouter->SoundCreate(virtualPath, isBgm);
            if (handle < 0) {
                std::ostringstream oss;
                oss << "[CSoundManager] soundCreate failed: path=" << virtualPath
                    << " isBgm=" << (isBgm ? "true" : "false");
                rt.EmitLog(JniLogLevel::kWarn, oss.str());
            }
            return MakeIntResult(handle);
        });
    runtime.RegisterMethodHandler(
        kSoundManagerCls, "soundPrepare", "(I)Z", false,
        [soundRouter](JniRuntime&, jobject, const std::vector<jvalue>& args) {
            return MakeBoolResult(!args.empty() && soundRouter->SoundPrepare(args[0].i));
        });
    runtime.RegisterMethodHandler(
        kSoundManagerCls, "soundPlay", "(IZ)Z", false,
        [soundRouter](JniRuntime&, jobject, const std::vector<jvalue>& args) {
            return MakeBoolResult(
                args.size() >= 2 && soundRouter->SoundPlay(args[0].i, args[1].z != JNI_FALSE));
        });
    runtime.RegisterMethodHandler(
        kSoundManagerCls, "soundSetVolume", "(II)Z", false,
        [soundRouter](JniRuntime&, jobject, const std::vector<jvalue>& args) {
            return MakeBoolResult(
                args.size() >= 2 && soundRouter->SoundSetVolume(args[0].i, args[1].i));
        });
    runtime.RegisterMethodHandler(
        kSoundManagerCls, "soundGetVolume", "(I)I", false,
        [soundRouter](JniRuntime&, jobject, const std::vector<jvalue>& args) {
            return MakeIntResult(args.empty() ? -1 : soundRouter->SoundGetVolume(args[0].i));
        });
    runtime.RegisterMethodHandler(
        kSoundManagerCls, "soundStop", "(I)Z", false,
        [soundRouter](JniRuntime&, jobject, const std::vector<jvalue>& args) {
            return MakeBoolResult(!args.empty() && soundRouter->SoundStop(args[0].i));
        });
    runtime.RegisterMethodHandler(
        kSoundManagerCls, "soundPause", "(I)Z", false,
        [soundRouter](JniRuntime&, jobject, const std::vector<jvalue>& args) {
            return MakeBoolResult(!args.empty() && soundRouter->SoundPause(args[0].i));
        });
    runtime.RegisterMethodHandler(
        kSoundManagerCls, "soundResume", "(I)Z", false,
        [soundRouter](JniRuntime&, jobject, const std::vector<jvalue>& args) {
            return MakeBoolResult(!args.empty() && soundRouter->SoundResume(args[0].i));
        });
    auto handleSoundDestroy = [soundRouter](JniRuntime&, jobject, const std::vector<jvalue>& args) {
        return MakeBoolResult(!args.empty() && soundRouter->SoundDestroy(args[0].i));
    };
    runtime.RegisterMethodHandler(kSoundManagerCls, "soundDestroy", "(I)Z", false, handleSoundDestroy);
    runtime.RegisterMethodHandler(kSoundManagerCls, "soundClose", "(I)Z", false, handleSoundDestroy);
    runtime.RegisterMethodHandler(
        kSoundManagerCls, "getCurrentPlaying", "(Z)I", false,
        [soundRouter](JniRuntime&, jobject, const std::vector<jvalue>& args) {
            return MakeIntResult(
                args.empty() ? -1 : soundRouter->GetCurrentPlaying(args[0].z != JNI_FALSE));
        });
    runtime.RegisterMethodHandler(
        kSoundManagerCls, "getVolume", "(Z)I", false,
        [soundRouter](JniRuntime&, jobject, const std::vector<jvalue>& args) {
            return MakeIntResult(
                args.empty() ? -1 : soundRouter->GetCategoryVolume(args[0].z != JNI_FALSE));
        });
    runtime.RegisterMethodHandler(
        kSoundManagerCls, "setVolume", "(IZ)Z", false,
        [soundRouter](JniRuntime&, jobject, const std::vector<jvalue>& args) {
            return MakeBoolResult(
                args.size() >= 2 &&
                soundRouter->SetCategoryVolume(args[0].i, args[1].z != JNI_FALSE));
        });
    runtime.RegisterMethodHandler(
        kSoundManagerCls, "stopCurrent", "(Z)V", false,
        [soundRouter](JniRuntime&, jobject, const std::vector<jvalue>& args) {
            if (!args.empty()) {
                soundRouter->StopCurrent(args[0].z != JNI_FALSE);
            }
            return jvalue{};
        });
    runtime.RegisterMethodHandler(
        kSoundManagerCls, "stopAll", "(Z)V", false,
        [soundRouter](JniRuntime&, jobject, const std::vector<jvalue>& args) {
            if (!args.empty()) {
                soundRouter->StopAll(args[0].z != JNI_FALSE);
            }
            return jvalue{};
        });

    RegisterTextInputHooks(
        runtime,
        callbacks.textInput != nullptr
            ? callbacks.textInput
            : std::make_shared<TextInputBridge>(callbacks.onRequestRender));
}

} // namespace inotia4::bridge::jni_bridge
