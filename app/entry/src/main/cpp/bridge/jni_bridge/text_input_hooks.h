#ifndef INOTIA4_BRIDGE_JNI_BRIDGE_TEXT_INPUT_HOOKS_H_
#define INOTIA4_BRIDGE_JNI_BRIDGE_TEXT_INPUT_HOOKS_H_

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "bridge/jni_bridge/jni_entry_wrappers.h"
#include "bridge/jni_bridge/jni_runtime.h"

namespace inotia4::bridge::jni_bridge {

enum class TextInputKind {
    kNone = 0,
    kUserInput = 1,
    kTextInput = 2,
};

// Thread-safe snapshot exposed to the host UI (e.g., ArkTS TextInput modal).
struct TextInputRequestSnapshot {
    bool active = false;
    uint64_t requestId = 0;
    TextInputKind kind = TextInputKind::kNone;
    int32_t textInputId = 0;
    int32_t inputType = 0;
    int32_t maxLength = 0;
    bool secure = false;
    std::string initialText;
    std::string placeholder;
};

struct TextInputInstanceState {
    int32_t id = 0;
    int32_t frame[4]{0, 0, 0, 0};
    int32_t textType = 0;
    int32_t maxLength = 0;
    int32_t alignHorizontal = 0;
    int32_t alignVertical = 0;
    int32_t textColor = 0;
    int32_t backColor = 0;
    int32_t keyboardType = 0;
    int32_t returnKeyType = 0;
    int32_t textSize = 0;
    int32_t autoCapType = 0;
    bool secure = false;
    bool focused = false;
    bool keyboardAlwaysShow = false;
    std::string text;
    std::string placeholder;
};

// Pure C++ bridge synchronizing JNI text input calls (render thread) with host UI prompts
// (ArkTS main thread), then marshaling submitted/cancelled UTF-8 bytes back on the render thread.
class TextInputBridge {
public:
    using WakeupCallback = std::function<void()>;

    explicit TextInputBridge(WakeupCallback onWakeup = {});
    void SetWakeupCallback(WakeupCallback onWakeup);
    void Reset();

    // Called from JNI handlers on the game/render thread.
    void OpenUserInput(int32_t inputType, std::string initialText);
    void DestroyUserInput();

    int32_t CreateTextInput(int32_t x, int32_t y, int32_t w, int32_t h, int32_t textType);
    bool DestroyTextInput(int32_t id);
    bool SetTextInputText(int32_t id, std::string text);
    bool SetTextInputMaxLength(int32_t id, int32_t maxLen);
    bool SetTextInputAlignmentHorizontal(int32_t id, int32_t align);
    bool SetTextInputAlignmentVertical(int32_t id, int32_t align);
    bool SetTextInputFrame(int32_t id, const int32_t frame[4]);
    bool SetTextInputTextColor(int32_t id, int32_t color);
    bool SetTextInputBackColor(int32_t id, int32_t color);
    bool SetTextInputKeyboardType(int32_t id, int32_t keyboardType);
    bool SetTextInputReturnKeyType(int32_t id, int32_t returnKeyType);
    bool SetTextInputSecure(int32_t id, bool secure);
    bool SetTextInputFocus(int32_t id, bool focused);
    bool SetTextInputTextSize(int32_t id, int32_t textSize);
    bool SetTextInputAutoCapType(int32_t id, int32_t autoCapType);
    bool SetTextInputPlaceHolder(int32_t id, std::string placeholder);
    bool SetTextInputKeyboardAlwaysShow(int32_t id, bool alwaysShow);
    int32_t RequestTextInputReturnForcedly(int32_t id);

    std::optional<TextInputInstanceState> GetTextInputInstance(int32_t id) const;

    // Called from the UI/NAPI thread.
    TextInputRequestSnapshot CurrentRequest() const;
    bool SubmitResult(uint64_t requestId, bool confirmed, std::string_view utf8Text);

    // Called from the EGL render thread inside GameController::TickFrame().
    size_t DrainPendingCallbacks(JniRuntime& runtime, const GameJniEntrypoints& entrypoints);
    size_t PendingCallbackCount() const;

    // Pure UTF-8 helpers (unit-tested for ASCII + CJK sequences).
    static int32_t Utf8CodePointCount(std::string_view utf8);
    static std::string TruncateUtf8CodePoints(std::string_view utf8, int32_t maxCodePoints);
    static std::string FormatRequestSnapshotJson(const TextInputRequestSnapshot& snapshot);

private:
    struct PendingCallback {
        TextInputKind kind = TextInputKind::kNone;
        std::vector<uint8_t> userInputBytes;
        int32_t textInputId = 0;
        int32_t textInputEventCode = 0;
    };

    void NotifyWakeup() const;
    void ActivatePromptLocked(
        TextInputKind kind,
        int32_t textInputId,
        int32_t inputType,
        int32_t maxLength,
        bool secure,
        std::string initialText,
        std::string placeholder);
    void SyncActiveTextInputLocked(const TextInputInstanceState& inst);
    void ClearPromptIfMatchesLocked(TextInputKind kind, int32_t textInputId);

    mutable std::mutex mutex_;
    WakeupCallback onWakeup_;
    uint64_t nextRequestId_ = 1;
    int32_t nextTextInputId_ = 1;
    TextInputRequestSnapshot activeRequest_{};
    std::map<int32_t, TextInputInstanceState> instances_;
    std::vector<PendingCallback> pendingCallbacks_;
};

// Registers JNI handlers for com/com2us/wrapper/ui/CUserInput and CTextInput.
void RegisterTextInputHooks(
    JniRuntime& runtime,
    const std::shared_ptr<TextInputBridge>& bridge);

} // namespace inotia4::bridge::jni_bridge

#endif // INOTIA4_BRIDGE_JNI_BRIDGE_TEXT_INPUT_HOOKS_H_
