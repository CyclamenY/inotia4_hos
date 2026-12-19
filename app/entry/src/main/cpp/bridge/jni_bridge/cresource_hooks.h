#ifndef INOTIA4_BRIDGE_JNI_BRIDGE_CRESOURCE_HOOKS_H_
#define INOTIA4_BRIDGE_JNI_BRIDGE_CRESOURCE_HOOKS_H_

#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "bridge/jni_bridge/jni_runtime.h"

namespace inotia4::bridge::jni_bridge {

struct SandboxResourceConfig {
    std::string filesDir;
    std::string packageName = "com.cyclameny.inotia4";
};

// Pure C++ resolver for Inotia 4 sandboxed assets and save directories.
// Handles:
// - Candidate asset directories (<filesDir>/assets/common, <filesDir>/assets, <filesDir>/common, <filesDir>)
// - Disguised `.jpg` extension mapping under `assets/common/game_res/` (docs/assets.md §1)
// - Redirecting Android `/sdcard/Android/data/<pkg>/files/resources/...` asset probes
// - Ensuring `<filesDir>/<packageName>/` exists for `appinfo.dat` / `save*.dat`
class SandboxResourceResolver {
public:
    explicit SandboxResourceResolver(SandboxResourceConfig config = {});

    const SandboxResourceConfig& Config() const { return config_; }

    // Normalizes an asset-relative path (forward slashes, strips leading '/', rejects '..').
    // Returns empty string if invalid/unsafe.
    static std::string NormalizeAssetKey(std::string_view rawPath);

    // Resolves an asset path such as "game_res/font.fnt", "font.fnt", or
    // "common/game_res/Default.png" to an existing file in the sandbox (trying `.jpg` fallback).
    // Returns empty string if not found.
    std::string ResolveAssetPath(std::string_view requestPath) const;

    // Translates Android runtime paths (e.g. `/sdcard/Android/data/.../files/resources/common//...`)
    // to the matching sandbox asset file when applicable. Returns empty string if not a mapped path.
    std::string TranslateAndroidPath(std::string_view posixPath) const;

    // Translates `/data/` or `/sdcard/` statfs targets to `filesDir`.
    std::string TranslateStatfsPath(std::string_view posixPath) const;

    // Returns `filesDir` with a single trailing '/' (matching CFunction.getUserDir contract).
    std::string UserDirWithTrailingSlash() const;

    // Returns `<filesDir>/<packageName>` (where CS_fsOpen / File::Open mode 0 reads/writes saves).
    std::string UserPackageDir() const;

    // Creates UserPackageDir() if missing. Returns true on success or if already present.
    bool EnsureUserPackageDir() const;

private:
    std::string ProbeCandidateFile(const std::string& baseDir, std::string_view relPath) const;

    SandboxResourceConfig config_;
    std::string normalizedFilesDir_;
};

// Manages open asset file descriptors returned through CResource.getFileDescriptorFromAsset.
class SandboxResourceRegistry {
public:
    static constexpr size_t kDefaultMaxOpenFds = 128;

    explicit SandboxResourceRegistry(
        SandboxResourceConfig config = {},
        size_t maxOpenFds = kDefaultMaxOpenFds);
    ~SandboxResourceRegistry();

    SandboxResourceRegistry(const SandboxResourceRegistry&) = delete;
    SandboxResourceRegistry& operator=(const SandboxResourceRegistry&) = delete;

    const SandboxResourceResolver& Resolver() const { return resolver_; }

    // Opens the resolved sandbox asset read-only and returns its fd (owned by registry until closed).
    // Writes offset (0) and length (file size) on success; writes (0, -1) and returns -1 on failure.
    int OpenAssetFd(std::string_view requestPath, int32_t* outOffset, int32_t* outLength);

    void CloseAssetFd(std::string_view requestPath);
    void CloseAll();
    size_t OpenFdCount() const;

private:
    struct OpenFdEntry {
        int fd = -1;
        std::string requestKey;
        std::string resolvedPath;
    };

    SandboxResourceResolver resolver_;
    size_t maxOpenFds_ = kDefaultMaxOpenFds;
    mutable std::mutex mutex_;
    std::deque<OpenFdEntry> openFds_;
};

// Registers minimal CResource and CFunction path/file handlers on `runtime`.
// Keeps `registry` alive inside registered lambdas via shared_ptr capture.
void RegisterSandboxJniHooks(
    JniRuntime& runtime,
    std::shared_ptr<SandboxResourceRegistry> registry);

} // namespace inotia4::bridge::jni_bridge

#endif // INOTIA4_BRIDGE_JNI_BRIDGE_CRESOURCE_HOOKS_H_
