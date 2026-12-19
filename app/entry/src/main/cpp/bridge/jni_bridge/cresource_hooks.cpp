#include "bridge/jni_bridge/cresource_hooks.h"

#include <fcntl.h>
#include <sys/stat.h>

#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <filesystem>
#include <sstream>
#include <system_error>
#include <utility>
#include <vector>

namespace inotia4::bridge::jni_bridge {
namespace {

namespace fs = std::filesystem;

std::string NormalizeSlashes(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    bool prevSlash = false;
    for (char ch : raw) {
        const char normalized = (ch == '\\') ? '/' : ch;
        if (normalized == '/') {
            if (!prevSlash) {
                out.push_back('/');
                prevSlash = true;
            }
        } else {
            out.push_back(normalized);
            prevSlash = false;
        }
    }
    while (out.size() > 1 && out.back() == '/') {
        out.pop_back();
    }
    return out;
}

bool EndsWith(std::string_view str, std::string_view suffix) {
    return str.size() >= suffix.size() &&
           str.compare(str.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool StartsWith(std::string_view str, std::string_view prefix) {
    return str.size() >= prefix.size() &&
           str.compare(0, prefix.size(), prefix) == 0;
}

bool IsRegularFile(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

int PosixOpenReadOnly(const char* path) {
#if defined(_WIN32)
    return ::_open(path, _O_RDONLY | _O_BINARY);
#else
    return ::open(path, O_RDONLY);
#endif
}

void PosixClose(int fd) {
    if (fd < 0) {
        return;
    }
#if defined(_WIN32)
    ::_close(fd);
#else
    ::close(fd);
#endif
}

int64_t PosixFdSize(int fd) {
    if (fd < 0) {
        return -1;
    }
#if defined(_WIN32)
    struct _stat64 st{};
    if (::_fstat64(fd, &st) != 0) {
        return -1;
    }
    return static_cast<int64_t>(st.st_size);
#else
    struct stat st{};
    if (::fstat(fd, &st) != 0) {
        return -1;
    }
    return static_cast<int64_t>(st.st_size);
#endif
}

} // namespace

SandboxResourceResolver::SandboxResourceResolver(SandboxResourceConfig config)
    : config_(std::move(config)) {
    if (config_.packageName.empty()) {
        config_.packageName = "com.cyclameny.inotia4";
    }
    normalizedFilesDir_ = NormalizeSlashes(config_.filesDir);
}

std::string SandboxResourceResolver::NormalizeAssetKey(std::string_view rawPath) {
    std::string cleaned = NormalizeSlashes(rawPath);
    while (!cleaned.empty() && cleaned.front() == '/') {
        cleaned.erase(cleaned.begin());
    }
    if (cleaned.empty()) {
        return {};
    }

    std::vector<std::string_view> parts;
    size_t start = 0;
    while (start < cleaned.size()) {
        const size_t slash = cleaned.find('/', start);
        const std::string_view seg = (slash == std::string::npos)
            ? std::string_view(cleaned).substr(start)
            : std::string_view(cleaned).substr(start, slash - start);
        if (seg == "..") {
            return {};
        }
        if (!seg.empty() && seg != ".") {
            parts.push_back(seg);
        }
        if (slash == std::string::npos) {
            break;
        }
        start = slash + 1;
    }
    if (parts.empty()) {
        return {};
    }

    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) {
            out.push_back('/');
        }
        out.append(parts[i]);
    }
    return out;
}

std::string SandboxResourceResolver::ProbeCandidateFile(
    const std::string& baseDir,
    std::string_view relPath) const {
    if (baseDir.empty() || relPath.empty()) {
        return {};
    }
    const fs::path direct = fs::path(baseDir) / fs::path(std::string(relPath));
    if (IsRegularFile(direct)) {
        return direct.generic_string();
    }
    if (!EndsWith(relPath, ".jpg")) {
        std::string withJpg(relPath);
        withJpg.append(".jpg");
        const fs::path jpgPath = fs::path(baseDir) / fs::path(withJpg);
        if (IsRegularFile(jpgPath)) {
            return jpgPath.generic_string();
        }
    }
    return {};
}

std::string SandboxResourceResolver::ResolveAssetPath(std::string_view requestPath) const {
    if (normalizedFilesDir_.empty()) {
        return {};
    }
    std::string key = NormalizeAssetKey(requestPath);
    if (key.empty()) {
        return {};
    }

    // Build relative candidates, stripping optional "assets/" or "common/" prefixes
    // and probing both direct and "game_res/" subdirectories.
    std::vector<std::string> relVariants;
    relVariants.push_back(key);
    if (StartsWith(key, "assets/")) {
        relVariants.push_back(key.substr(7));
    }
    if (StartsWith(key, "common/")) {
        relVariants.push_back(key.substr(7));
    }
    if (StartsWith(key, "assets/common/")) {
        relVariants.push_back(key.substr(14));
    }

    const size_t baseVariantCount = relVariants.size();
    for (size_t i = 0; i < baseVariantCount; ++i) {
        const std::string& v = relVariants[i];
        if (!v.empty() && !StartsWith(v, "game_res/")) {
            relVariants.push_back("game_res/" + v);
        }
    }

    const std::array<std::string, 4> baseDirs = {
        normalizedFilesDir_ + "/assets/common",
        normalizedFilesDir_ + "/assets",
        normalizedFilesDir_ + "/common",
        normalizedFilesDir_,
    };

    for (const std::string& base : baseDirs) {
        for (const std::string& rel : relVariants) {
            std::string hit = ProbeCandidateFile(base, rel);
            if (!hit.empty()) {
                return hit;
            }
        }
    }
    return {};
}

std::string SandboxResourceResolver::TranslateAndroidPath(std::string_view posixPath) const {
    if (posixPath.empty() || normalizedFilesDir_.empty()) {
        return {};
    }
    const std::string normalized = NormalizeSlashes(posixPath);

    // File::GetFullPathName mode 3 probes:
    //   /sdcard/Android/data/<pkg>/files/resources/<locale_or_common>/<assetFolder>/<name>
    constexpr std::string_view kSdcardPrefix = "/sdcard/Android/data/";
    constexpr std::string_view kResourcesMarker = "/files/resources/";
    if (StartsWith(normalized, kSdcardPrefix)) {
        const size_t markerPos = normalized.find(kResourcesMarker, kSdcardPrefix.size());
        if (markerPos != std::string::npos) {
            const size_t afterMarker = markerPos + kResourcesMarker.size();
            const size_t nextSlash = normalized.find('/', afterMarker);
            if (nextSlash != std::string::npos && nextSlash + 1 < normalized.size()) {
                const std::string_view rel = std::string_view(normalized).substr(nextSlash + 1);
                std::string resolved = ResolveAssetPath(rel);
                if (!resolved.empty()) {
                    return resolved;
                }
            }
        }

        // Also map /sdcard/Android/data/<pkg>/files/<rel> (e.g. texture.store) into user dir.
        constexpr std::string_view kFilesMarker = "/files/";
        const size_t filesPos = normalized.find(kFilesMarker, kSdcardPrefix.size());
        if (filesPos != std::string::npos) {
            const std::string_view rel =
                std::string_view(normalized).substr(filesPos + kFilesMarker.size());
            const std::string key = NormalizeAssetKey(rel);
            if (!key.empty()) {
                return UserPackageDir() + "/" + key;
            }
        }
    }
    return {};
}

std::string SandboxResourceResolver::TranslateStatfsPath(std::string_view posixPath) const {
    if (normalizedFilesDir_.empty()) {
        return std::string(posixPath);
    }
    if (posixPath == "/data/" || posixPath == "/data" ||
        posixPath == "/sdcard/" || posixPath == "/sdcard") {
        return normalizedFilesDir_;
    }
    return std::string(posixPath);
}

std::string SandboxResourceResolver::UserDirWithTrailingSlash() const {
    if (normalizedFilesDir_.empty()) {
        return "/";
    }
    return normalizedFilesDir_ + "/";
}

std::string SandboxResourceResolver::UserPackageDir() const {
    return UserDirWithTrailingSlash() + config_.packageName;
}

bool SandboxResourceResolver::EnsureUserPackageDir() const {
    if (normalizedFilesDir_.empty()) {
        return false;
    }
    std::error_code ec;
    fs::create_directories(fs::path(UserPackageDir()), ec);
    return !ec;
}

SandboxResourceRegistry::SandboxResourceRegistry(
    SandboxResourceConfig config,
    size_t maxOpenFds)
    : resolver_(std::move(config)),
      maxOpenFds_(maxOpenFds) {}

SandboxResourceRegistry::~SandboxResourceRegistry() {
    CloseAll();
}

int SandboxResourceRegistry::OpenAssetFd(
    std::string_view requestPath,
    int32_t* outOffset,
    int32_t* outLength) {
    if (outOffset != nullptr) *outOffset = 0;
    if (outLength != nullptr) *outLength = -1;

    const std::string key = SandboxResourceResolver::NormalizeAssetKey(requestPath);
    const std::string resolvedPath = resolver_.ResolveAssetPath(requestPath);
    if (key.empty() || resolvedPath.empty()) {
        return -1;
    }

    const int fd = PosixOpenReadOnly(resolvedPath.c_str());
    if (fd < 0) {
        return -1;
    }
    const int64_t size = PosixFdSize(fd);
    if (size < 0 || size > INT32_MAX) {
        PosixClose(fd);
        return -1;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        // Evict oldest FDs before appending so map transitions cannot exhaust RLIMIT_NOFILE
        // even when libgame.so calls getFileDescriptor without a matching closeFileDescriptor.
        if (maxOpenFds_ > 0) {
            while (openFds_.size() >= maxOpenFds_) {
                PosixClose(openFds_.front().fd);
                openFds_.pop_front();
            }
        }
        openFds_.push_back(OpenFdEntry{fd, key, resolvedPath});
    }

    if (outOffset != nullptr) *outOffset = 0;
    if (outLength != nullptr) *outLength = static_cast<int32_t>(size);
    return fd;
}

void SandboxResourceRegistry::CloseAssetFd(std::string_view requestPath) {
    const std::string key = SandboxResourceResolver::NormalizeAssetKey(requestPath);
    if (key.empty()) {
        return;
    }
    const std::string resolvedPath = resolver_.ResolveAssetPath(requestPath);
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = openFds_.begin(); it != openFds_.end();) {
        const bool matchKey = (it->requestKey == key);
        const bool matchResolved = !resolvedPath.empty() && (it->resolvedPath == resolvedPath);
        if (matchKey || matchResolved) {
            PosixClose(it->fd);
            it = openFds_.erase(it);
        } else {
            ++it;
        }
    }
}

void SandboxResourceRegistry::CloseAll() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& entry : openFds_) {
        PosixClose(entry.fd);
    }
    openFds_.clear();
}

size_t SandboxResourceRegistry::OpenFdCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return openFds_.size();
}

void RegisterSandboxJniHooks(
    JniRuntime& runtime,
    std::shared_ptr<SandboxResourceRegistry> registry) {
    if (!registry) {
        return;
    }
    registry->Resolver().EnsureUserPackageDir();

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/function/CResource",
        "getFileDescriptorFromAsset",
        "(Ljava/lang/String;[I)Ljava/io/FileDescriptor;",
        true,
        [registry](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            jvalue out{};
            if (args.empty() || args[0].l == nullptr) {
                return out;
            }
            const std::string assetPath = rt.GetStringUtf8(reinterpret_cast<jstring>(args[0].l));
            int32_t offset = 0;
            int32_t length = -1;
            const int fd = registry->OpenAssetFd(assetPath, &offset, &length);

            if (args.size() >= 2 && args[1].l != nullptr) {
                auto* env = rt.Env();
                auto* arr = reinterpret_cast<jintArray>(args[1].l);
                if (env->functions->GetArrayLength(env, arr) >= 2) {
                    const jint info[2] = {static_cast<jint>(offset), static_cast<jint>(length)};
                    env->functions->SetIntArrayRegion(env, arr, 0, 2, info);
                }
            }

            if (fd < 0) {
                std::ostringstream oss;
                oss << "[CResource] asset not found: path=" << assetPath;
                rt.EmitLog(JniLogLevel::kWarn, oss.str());
                return out;
            }

            std::ostringstream oss;
            oss << "[CResource] opened asset: path=" << assetPath << " fd=" << fd
                << " size=" << length;
            rt.EmitLog(JniLogLevel::kInfo, oss.str());
            out.l = rt.CreateFakeFileDescriptor(fd, offset, length);
            return out;
        });

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/function/CResource",
        "closeFileDescriptor",
        "(Ljava/lang/String;)V",
        true,
        [registry](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            if (!args.empty() && args[0].l != nullptr) {
                const std::string assetPath = rt.GetStringUtf8(reinterpret_cast<jstring>(args[0].l));
                registry->CloseAssetFd(assetPath);
            }
            return jvalue{};
        });

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/function/CResource",
        "closeFileDescriptorAll",
        "()V",
        true,
        [registry](JniRuntime&, jobject, const std::vector<jvalue>&) {
            registry->CloseAll();
            return jvalue{};
        });

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/function/CFunction",
        "getUserDir",
        "()Ljava/lang/String;",
        true,
        [registry](JniRuntime& rt, jobject, const std::vector<jvalue>&) {
            jvalue out{};
            const std::string dir = registry->Resolver().UserDirWithTrailingSlash();
            out.l = rt.Env()->functions->NewStringUTF(rt.Env(), dir.c_str());
            return out;
        });

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/function/CFunction",
        "getPackageName",
        "()Ljava/lang/String;",
        true,
        [registry](JniRuntime& rt, jobject, const std::vector<jvalue>&) {
            jvalue out{};
            const std::string& pkg = registry->Resolver().Config().packageName;
            out.l = rt.Env()->functions->NewStringUTF(rt.Env(), pkg.c_str());
            return out;
        });

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/function/CFunction",
        "getApkFilePath",
        "()Ljava/lang/String;",
        true,
        [registry](JniRuntime& rt, jobject, const std::vector<jvalue>&) {
            jvalue out{};
            const std::string apkFallback =
                registry->Resolver().UserDirWithTrailingSlash() + "assets";
            out.l = rt.Env()->functions->NewStringUTF(rt.Env(), apkFallback.c_str());
            return out;
        });

    auto registerStaticString = [&runtime](const char* methodName, const char* value) {
        const std::string valCopy(value);
        runtime.RegisterMethodHandler(
            "com/com2us/wrapper/function/CFunction",
            methodName,
            "()Ljava/lang/String;",
            true,
            [valCopy](JniRuntime& rt, jobject, const std::vector<jvalue>&) {
                jvalue out{};
                out.l = rt.Env()->functions->NewStringUTF(rt.Env(), valCopy.c_str());
                return out;
            });
    };
    registerStaticString("getInitialCountry", "CN");
    registerStaticString("getCountry", "CN");
    registerStaticString("getInitialLanguage", "zh");
    registerStaticString("getLanguage", "zh");
    registerStaticString("getDeviceModel", "HarmonyOS");
    registerStaticString("getSystemVersion", "6.0");
}

} // namespace inotia4::bridge::jni_bridge
