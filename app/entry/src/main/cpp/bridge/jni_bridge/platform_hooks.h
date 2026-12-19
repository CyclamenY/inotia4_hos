#ifndef INOTIA4_BRIDGE_JNI_BRIDGE_PLATFORM_HOOKS_H_
#define INOTIA4_BRIDGE_JNI_BRIDGE_PLATFORM_HOOKS_H_

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "bridge/audio/audio_stub.h"
#include "bridge/audio/sound_router.h"
#include "bridge/jni_bridge/cresource_hooks.h"
#include "bridge/jni_bridge/jni_entry_wrappers.h"
#include "bridge/jni_bridge/jni_runtime.h"
#include "bridge/jni_bridge/text_input_hooks.h"
#include "bridge/jni_bridge/xml_string_store.h"

namespace inotia4::bridge::jni_bridge {

// Thread-safe key-value store backing CUtility.getAppProperty / setAppProperty / removeAppProperty.
class AppPropertyStore {
public:
    explicit AppPropertyStore(std::string persistFilePath = {});

    std::optional<std::vector<uint8_t>> Get(const std::vector<uint8_t>& key) const;
    void Set(const std::vector<uint8_t>& key, std::vector<uint8_t> value);
    void Remove(const std::vector<uint8_t>& key);
    size_t Size() const;

private:
    void LoadLocked();
    void SaveLocked() const;

    std::string persistFilePath_;
    mutable std::mutex mutex_;
    std::map<std::vector<uint8_t>, std::vector<uint8_t>> entries_;
};

// Thread-safe bridge between WrapperUserDefined.ExitPopup / CFunction.onExitApplication
// on the render thread and the ArkTS confirmation modal on the UI thread.
struct ExitPromptSnapshot {
    bool active = false;
    uint64_t requestId = 0;
    std::string title;
    std::string message;
    std::string buttonLabels;
    bool exitRequested = false;
};

class ExitPromptBridge {
public:
    using WakeupCallback = std::function<void()>;

    explicit ExitPromptBridge(WakeupCallback onWakeup = {});
    void SetWakeupCallback(WakeupCallback onWakeup);
    void Reset();

    // Called from JNI handlers on the game/render thread.
    void OpenExitPopup(std::string title, std::string message, std::string buttonLabels);
    void RequestExitApplication();

    // Called from the UI/NAPI thread.
    ExitPromptSnapshot CurrentPrompt() const;
    bool SubmitResult(uint64_t requestId, bool confirmed);

    // Called from the EGL render thread inside GameController::TickFrame().
    size_t DrainPendingCallbacks(JniRuntime& runtime, const GameJniEntrypoints& entrypoints);
    size_t PendingCallbackCount() const;

    static std::string FormatPromptSnapshotJson(const ExitPromptSnapshot& snapshot);

private:
    void NotifyWakeup() const;

    mutable std::mutex mutex_;
    WakeupCallback onWakeup_;
    uint64_t nextRequestId_ = 1;
    ExitPromptSnapshot activePrompt_{};
    bool pendingNativeExitCb_ = false;
};

struct PlatformJniCallbacks {
    std::function<void()> onRequestRender;
    SymbolLookupFn symbolLookup;
    std::shared_ptr<SandboxResourceRegistry> resourceRegistry;
    std::shared_ptr<AppPropertyStore> appProperties;
    std::shared_ptr<XmlStringStore> xmlStrings;
    std::shared_ptr<TextInputBridge> textInput;
    std::shared_ptr<ExitPromptBridge> exitPrompt;
    bridge::audio::IAudioBackend* audioBackend = nullptr;
    std::shared_ptr<bridge::audio::SoundManagerRouter> soundRouter;
};

// Registers render, property, hash, memory, offline HTTP, and offline ActiveUser
// callbacks required to progress from boot through resource loading to the title screen.
void RegisterPlatformJniHooks(JniRuntime& runtime, PlatformJniCallbacks callbacks);

} // namespace inotia4::bridge::jni_bridge

#endif // INOTIA4_BRIDGE_JNI_BRIDGE_PLATFORM_HOOKS_H_
