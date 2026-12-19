#include "bridge/jni_bridge/text_input_hooks.h"

#include <algorithm>
#include <sstream>
#include <utility>

#include "bridge/jni_bridge/json_escape.h"

namespace inotia4::bridge::jni_bridge {

namespace {

// Com2uS CTextInput.nativeCallback(id, eventCode): eventCode 0 signals Return / input commit.
constexpr jint kCTextInputReturnEventCode = 0;

jvalue MakeBoolResult(bool val) {
    jvalue v{};
    v.z = val ? JNI_TRUE : JNI_FALSE;
    return v;
}

jvalue MakeIntResult(jint val) {
    jvalue v{};
    v.i = val;
    return v;
}

std::string ReadByteArrayAsUtf8(JniRuntime& rt, jbyteArray arr) {
    if (arr == nullptr) {
        return {};
    }
    const jsize len = rt.Env()->functions->GetArrayLength(rt.Env(), arr);
    if (len <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(len), '\0');
    rt.Env()->functions->GetByteArrayRegion(
        rt.Env(), arr, 0, len, reinterpret_cast<jbyte*>(out.data()));
    return out;
}

jbyteArray MakeByteArray(JniRuntime& rt, const void* data, size_t size) {
    const jsize len = static_cast<jsize>(size);
    jbyteArray arr = rt.Env()->functions->NewByteArray(rt.Env(), len);
    if (arr != nullptr && len > 0 && data != nullptr) {
        rt.Env()->functions->SetByteArrayRegion(
            rt.Env(), arr, 0, len, reinterpret_cast<const jbyte*>(data));
    }
    return arr;
}

std::vector<uint8_t> StringToBytes(std::string_view text) {
    return std::vector<uint8_t>(text.begin(), text.end());
}

template <typename GetterFn>
void RegisterTextInputIntGetter(
    JniRuntime& runtime,
    const std::shared_ptr<TextInputBridge>& bridge,
    const char* methodName,
    GetterFn getter) {
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/ui/CTextInput",
        methodName,
        "(I)I",
        false,
        [bridge, getter](JniRuntime&, jobject, const std::vector<jvalue>& args) {
            if (bridge == nullptr || args.empty()) {
                return MakeIntResult(0);
            }
            const auto inst = bridge->GetTextInputInstance(args[0].i);
            if (!inst.has_value()) {
                return MakeIntResult(0);
            }
            return MakeIntResult(getter(*inst));
        });
}

template <typename SetterFn>
void RegisterTextInputIntSetter(
    JniRuntime& runtime,
    const std::shared_ptr<TextInputBridge>& bridge,
    const char* methodName,
    SetterFn setter) {
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/ui/CTextInput",
        methodName,
        "(II)Z",
        false,
        [bridge, setter](JniRuntime&, jobject, const std::vector<jvalue>& args) {
            if (bridge == nullptr || args.size() < 2) {
                return MakeBoolResult(false);
            }
            return MakeBoolResult((bridge.get()->*setter)(args[0].i, args[1].i));
        });
}

template <typename SetterFn>
void RegisterTextInputBoolSetter(
    JniRuntime& runtime,
    const std::shared_ptr<TextInputBridge>& bridge,
    const char* methodName,
    SetterFn setter) {
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/ui/CTextInput",
        methodName,
        "(IZ)Z",
        false,
        [bridge, setter](JniRuntime&, jobject, const std::vector<jvalue>& args) {
            if (bridge == nullptr || args.size() < 2) {
                return MakeBoolResult(false);
            }
            return MakeBoolResult((bridge.get()->*setter)(args[0].i, args[1].z == JNI_TRUE));
        });
}

template <typename SetterFn>
void RegisterTextInputByteArraySetter(
    JniRuntime& runtime,
    const std::shared_ptr<TextInputBridge>& bridge,
    const char* methodName,
    SetterFn setter) {
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/ui/CTextInput",
        methodName,
        "(I[B)Z",
        false,
        [bridge, setter](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            if (bridge == nullptr || args.size() < 2) {
                return MakeBoolResult(false);
            }
            std::string utf8 = ReadByteArrayAsUtf8(
                rt, reinterpret_cast<jbyteArray>(args[1].l));
            return MakeBoolResult((bridge.get()->*setter)(args[0].i, std::move(utf8)));
        });
}

template <typename FieldAccessor>
void RegisterTextInputByteArrayGetter(
    JniRuntime& runtime,
    const std::shared_ptr<TextInputBridge>& bridge,
    const char* methodName,
    FieldAccessor accessor) {
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/ui/CTextInput",
        methodName,
        "(I)[B",
        false,
        [bridge, accessor](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            jvalue out{};
            if (bridge == nullptr || args.empty()) {
                return out;
            }
            const auto inst = bridge->GetTextInputInstance(args[0].i);
            if (!inst.has_value()) {
                return out;
            }
            const std::string& val = accessor(*inst);
            out.l = MakeByteArray(rt, val.data(), val.size());
            return out;
        });
}

} // namespace

TextInputBridge::TextInputBridge(WakeupCallback onWakeup)
    : onWakeup_(std::move(onWakeup)) {}

void TextInputBridge::SetWakeupCallback(WakeupCallback onWakeup) {
    std::lock_guard<std::mutex> lock(mutex_);
    onWakeup_ = std::move(onWakeup);
}

void TextInputBridge::Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    nextTextInputId_ = 1;
    activeRequest_ = TextInputRequestSnapshot{};
    instances_.clear();
    pendingCallbacks_.clear();
}

void TextInputBridge::NotifyWakeup() const {
    WakeupCallback cb;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cb = onWakeup_;
    }
    if (cb) {
        cb();
    }
}

void TextInputBridge::ActivatePromptLocked(
    TextInputKind kind,
    int32_t textInputId,
    int32_t inputType,
    int32_t maxLength,
    bool secure,
    std::string initialText,
    std::string placeholder) {
    activeRequest_.active = true;
    activeRequest_.requestId = nextRequestId_++;
    activeRequest_.kind = kind;
    activeRequest_.textInputId = textInputId;
    activeRequest_.inputType = inputType;
    activeRequest_.maxLength = std::max<int32_t>(0, maxLength);
    activeRequest_.secure = secure;
    activeRequest_.initialText = std::move(initialText);
    activeRequest_.placeholder = std::move(placeholder);
}

void TextInputBridge::SyncActiveTextInputLocked(const TextInputInstanceState& inst) {
    if (!activeRequest_.active ||
        activeRequest_.kind != TextInputKind::kTextInput ||
        activeRequest_.textInputId != inst.id) {
        return;
    }
    // Bump requestId so ArkTS polling detects live property updates on the active field.
    ActivatePromptLocked(
        TextInputKind::kTextInput,
        inst.id,
        inst.textType,
        inst.maxLength,
        inst.secure,
        inst.text,
        inst.placeholder);
}

void TextInputBridge::ClearPromptIfMatchesLocked(TextInputKind kind, int32_t textInputId) {
    if (!activeRequest_.active || activeRequest_.kind != kind) {
        return;
    }
    if (kind == TextInputKind::kTextInput && activeRequest_.textInputId != textInputId) {
        return;
    }
    activeRequest_ = TextInputRequestSnapshot{};
}

void TextInputBridge::OpenUserInput(int32_t inputType, std::string initialText) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ActivatePromptLocked(
            TextInputKind::kUserInput,
            0,
            inputType,
            0,
            false,
            std::move(initialText),
            {});
    }
    NotifyWakeup();
}

void TextInputBridge::DestroyUserInput() {
    std::lock_guard<std::mutex> lock(mutex_);
    ClearPromptIfMatchesLocked(TextInputKind::kUserInput, 0);
}

int32_t TextInputBridge::CreateTextInput(
    int32_t x,
    int32_t y,
    int32_t w,
    int32_t h,
    int32_t textType) {
    std::lock_guard<std::mutex> lock(mutex_);
    const int32_t id = nextTextInputId_++;
    TextInputInstanceState inst;
    inst.id = id;
    inst.frame[0] = x;
    inst.frame[1] = y;
    inst.frame[2] = w;
    inst.frame[3] = h;
    inst.textType = textType;
    instances_.emplace(id, std::move(inst));
    return id;
}

bool TextInputBridge::DestroyTextInput(int32_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto erased = instances_.erase(id);
    ClearPromptIfMatchesLocked(TextInputKind::kTextInput, id);
    return erased > 0;
}

bool TextInputBridge::SetTextInputText(int32_t id, std::string text) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(id);
    if (it == instances_.end()) {
        return false;
    }
    if (it->second.maxLength > 0) {
        it->second.text = TruncateUtf8CodePoints(text, it->second.maxLength);
    } else {
        it->second.text = std::move(text);
    }
    SyncActiveTextInputLocked(it->second);
    return true;
}

bool TextInputBridge::SetTextInputMaxLength(int32_t id, int32_t maxLen) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(id);
    if (it == instances_.end()) {
        return false;
    }
    it->second.maxLength = std::max<int32_t>(0, maxLen);
    if (it->second.maxLength > 0) {
        it->second.text = TruncateUtf8CodePoints(it->second.text, it->second.maxLength);
    }
    SyncActiveTextInputLocked(it->second);
    return true;
}

bool TextInputBridge::SetTextInputAlignmentHorizontal(int32_t id, int32_t align) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(id);
    if (it == instances_.end()) {
        return false;
    }
    it->second.alignHorizontal = align;
    return true;
}

bool TextInputBridge::SetTextInputAlignmentVertical(int32_t id, int32_t align) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(id);
    if (it == instances_.end()) {
        return false;
    }
    it->second.alignVertical = align;
    return true;
}

bool TextInputBridge::SetTextInputFrame(int32_t id, const int32_t frame[4]) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(id);
    if (it == instances_.end() || frame == nullptr) {
        return false;
    }
    for (int i = 0; i < 4; ++i) {
        it->second.frame[i] = frame[i];
    }
    return true;
}

bool TextInputBridge::SetTextInputTextColor(int32_t id, int32_t color) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(id);
    if (it == instances_.end()) {
        return false;
    }
    it->second.textColor = color;
    return true;
}

bool TextInputBridge::SetTextInputBackColor(int32_t id, int32_t color) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(id);
    if (it == instances_.end()) {
        return false;
    }
    it->second.backColor = color;
    return true;
}

bool TextInputBridge::SetTextInputKeyboardType(int32_t id, int32_t keyboardType) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(id);
    if (it == instances_.end()) {
        return false;
    }
    it->second.keyboardType = keyboardType;
    return true;
}

bool TextInputBridge::SetTextInputReturnKeyType(int32_t id, int32_t returnKeyType) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(id);
    if (it == instances_.end()) {
        return false;
    }
    it->second.returnKeyType = returnKeyType;
    return true;
}

bool TextInputBridge::SetTextInputSecure(int32_t id, bool secure) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(id);
    if (it == instances_.end()) {
        return false;
    }
    it->second.secure = secure;
    SyncActiveTextInputLocked(it->second);
    return true;
}

bool TextInputBridge::SetTextInputFocus(int32_t id, bool focused) {
    bool shouldWakeup = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = instances_.find(id);
        if (it == instances_.end()) {
            return false;
        }
        it->second.focused = focused;
        if (focused) {
            ActivatePromptLocked(
                TextInputKind::kTextInput,
                id,
                it->second.textType,
                it->second.maxLength,
                it->second.secure,
                it->second.text,
                it->second.placeholder);
            shouldWakeup = true;
        } else {
            ClearPromptIfMatchesLocked(TextInputKind::kTextInput, id);
        }
    }
    if (shouldWakeup) {
        NotifyWakeup();
    }
    return true;
}

bool TextInputBridge::SetTextInputTextSize(int32_t id, int32_t textSize) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(id);
    if (it == instances_.end()) {
        return false;
    }
    it->second.textSize = textSize;
    return true;
}

bool TextInputBridge::SetTextInputAutoCapType(int32_t id, int32_t autoCapType) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(id);
    if (it == instances_.end()) {
        return false;
    }
    it->second.autoCapType = autoCapType;
    return true;
}

bool TextInputBridge::SetTextInputPlaceHolder(int32_t id, std::string placeholder) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(id);
    if (it == instances_.end()) {
        return false;
    }
    it->second.placeholder = std::move(placeholder);
    SyncActiveTextInputLocked(it->second);
    return true;
}

bool TextInputBridge::SetTextInputKeyboardAlwaysShow(int32_t id, bool alwaysShow) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(id);
    if (it == instances_.end()) {
        return false;
    }
    it->second.keyboardAlwaysShow = alwaysShow;
    return true;
}

int32_t TextInputBridge::RequestTextInputReturnForcedly(int32_t id) {
    bool queued = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = instances_.find(id);
        if (it == instances_.end()) {
            return 0;
        }
        PendingCallback cb;
        cb.kind = TextInputKind::kTextInput;
        cb.textInputId = id;
        cb.textInputEventCode = kCTextInputReturnEventCode;
        pendingCallbacks_.push_back(std::move(cb));
        queued = true;
    }
    if (queued) {
        NotifyWakeup();
    }
    return 1;
}

std::optional<TextInputInstanceState> TextInputBridge::GetTextInputInstance(int32_t id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instances_.find(id);
    if (it == instances_.end()) {
        return std::nullopt;
    }
    return it->second;
}

TextInputRequestSnapshot TextInputBridge::CurrentRequest() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return activeRequest_;
}

bool TextInputBridge::SubmitResult(
    uint64_t requestId,
    bool confirmed,
    std::string_view utf8Text) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!activeRequest_.active || activeRequest_.requestId != requestId) {
            return false;
        }
        const TextInputRequestSnapshot snap = activeRequest_;
        activeRequest_ = TextInputRequestSnapshot{};

        if (snap.kind == TextInputKind::kUserInput) {
            std::string chosen = confirmed
                ? TruncateUtf8CodePoints(utf8Text, snap.maxLength)
                : snap.initialText;
            PendingCallback cb;
            cb.kind = TextInputKind::kUserInput;
            cb.userInputBytes = StringToBytes(chosen);
            pendingCallbacks_.push_back(std::move(cb));
        } else if (snap.kind == TextInputKind::kTextInput) {
            auto it = instances_.find(snap.textInputId);
            if (it != instances_.end()) {
                it->second.focused = false;
                if (confirmed) {
                    it->second.text = TruncateUtf8CodePoints(utf8Text, it->second.maxLength);
                    PendingCallback cb;
                    cb.kind = TextInputKind::kTextInput;
                    cb.textInputId = snap.textInputId;
                    cb.textInputEventCode = kCTextInputReturnEventCode;
                    pendingCallbacks_.push_back(std::move(cb));
                }
            }
        }
    }
    NotifyWakeup();
    return true;
}

size_t TextInputBridge::DrainPendingCallbacks(
    JniRuntime& runtime,
    const GameJniEntrypoints& entrypoints) {
    std::vector<PendingCallback> batch;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pendingCallbacks_.empty()) {
            return 0;
        }
        batch.swap(pendingCallbacks_);
    }

    for (const auto& cb : batch) {
        if (cb.kind == TextInputKind::kUserInput) {
            jbyteArray arr = MakeByteArray(
                runtime, cb.userInputBytes.data(), cb.userInputBytes.size());
            if (arr == nullptr) {
                runtime.EmitLog(
                    JniLogLevel::kWarn,
                    "TextInputBridge: NewByteArray failed for CUserInput callback");
                continue;
            }
            std::ostringstream oss;
            oss << "TextInputBridge: dispatch CUserInput_nativeCallback bytes="
                << cb.userInputBytes.size();
            runtime.EmitLog(JniLogLevel::kInfo, oss.str());
            entrypoints.CUserInputNativeCallback(runtime, arr);
            runtime.Env()->functions->DeleteLocalRef(runtime.Env(), arr);
        } else if (cb.kind == TextInputKind::kTextInput) {
            std::ostringstream oss;
            oss << "TextInputBridge: dispatch CTextInput_nativeCallback id="
                << cb.textInputId << " event=" << cb.textInputEventCode;
            runtime.EmitLog(JniLogLevel::kInfo, oss.str());
            entrypoints.CTextInputNativeCallback(
                runtime,
                cb.textInputId,
                cb.textInputEventCode);
        }
    }
    return batch.size();
}

size_t TextInputBridge::PendingCallbackCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pendingCallbacks_.size();
}

int32_t TextInputBridge::Utf8CodePointCount(std::string_view utf8) {
    int32_t count = 0;
    for (unsigned char ch : utf8) {
        if ((ch & 0xC0u) != 0x80u) {
            ++count;
        }
    }
    return count;
}

std::string TextInputBridge::TruncateUtf8CodePoints(
    std::string_view utf8,
    int32_t maxCodePoints) {
    if (maxCodePoints <= 0) {
        return std::string(utf8);
    }
    size_t i = 0;
    int32_t count = 0;
    while (i < utf8.size()) {
        if (count >= maxCodePoints) {
            return std::string(utf8.substr(0, i));
        }
        const unsigned char ch = static_cast<unsigned char>(utf8[i]);
        size_t seqLen = 1;
        if (ch < 0x80u) {
            seqLen = 1;
        } else if ((ch & 0xE0u) == 0xC0u) {
            seqLen = 2;
        } else if ((ch & 0xF0u) == 0xE0u) {
            seqLen = 3;
        } else if ((ch & 0xF8u) == 0xF0u) {
            seqLen = 4;
        }
        i = std::min(utf8.size(), i + seqLen);
        ++count;
    }
    return std::string(utf8);
}

std::string TextInputBridge::FormatRequestSnapshotJson(
    const TextInputRequestSnapshot& snapshot) {
    std::ostringstream oss;
    oss << "{\"active\":" << (snapshot.active ? "true" : "false")
        << ",\"requestId\":" << snapshot.requestId
        << ",\"kind\":" << static_cast<int>(snapshot.kind)
        << ",\"textInputId\":" << snapshot.textInputId
        << ",\"inputType\":" << snapshot.inputType
        << ",\"maxLength\":" << snapshot.maxLength
        << ",\"secure\":" << (snapshot.secure ? "true" : "false")
        << ",\"initialText\":\"";
    AppendJsonEscaped(oss, snapshot.initialText);
    oss << "\",\"placeholder\":\"";
    AppendJsonEscaped(oss, snapshot.placeholder);
    oss << "\"}";
    return oss.str();
}

void RegisterTextInputHooks(
    JniRuntime& runtime,
    const std::shared_ptr<TextInputBridge>& bridge) {
    for (const char* clsName :
         {"com/com2us/wrapper/ui/CUserInput", "com/com2us/wrapper/ui/CTextInput"}) {
        if (jclass cls = runtime.EnsureClass(clsName)) {
            runtime.Env()->functions->DeleteLocalRef(runtime.Env(), cls);
        }
    }

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/ui/CUserInput",
        "createUserInput",
        "(I)V",
        false,
        [bridge](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            const jint inputType = args.empty() ? 0 : args[0].i;
            std::ostringstream oss;
            oss << "CUserInput.createUserInput(type=" << inputType << ")";
            rt.EmitLog(JniLogLevel::kInfo, oss.str());
            if (bridge != nullptr) {
                bridge->OpenUserInput(inputType, {});
            }
            return jvalue{};
        });

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/ui/CUserInput",
        "createUserInput",
        "(I[B)V",
        false,
        [bridge](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            const jint inputType = args.empty() ? 0 : args[0].i;
            const std::string initial = args.size() >= 2
                ? ReadByteArrayAsUtf8(rt, reinterpret_cast<jbyteArray>(args[1].l))
                : std::string{};
            std::ostringstream oss;
            oss << "CUserInput.createUserInputEx(type=" << inputType
                << ", bytes=" << initial.size() << ")";
            rt.EmitLog(JniLogLevel::kInfo, oss.str());
            if (bridge != nullptr) {
                bridge->OpenUserInput(inputType, initial);
            }
            return jvalue{};
        });

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/ui/CUserInput",
        "destroyUserInput",
        "()V",
        false,
        [bridge](JniRuntime& rt, jobject, const std::vector<jvalue>&) {
            rt.EmitLog(JniLogLevel::kInfo, "CUserInput.destroyUserInput()");
            if (bridge != nullptr) {
                bridge->DestroyUserInput();
            }
            return jvalue{};
        });

    // CTextInput creation / destruction
    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/ui/CTextInput",
        "create",
        "(IIIII)I",
        false,
        [bridge](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            if (bridge == nullptr || args.size() < 5) {
                return MakeIntResult(0);
            }
            const int32_t id = bridge->CreateTextInput(
                args[0].i, args[1].i, args[2].i, args[3].i, args[4].i);
            std::ostringstream oss;
            oss << "CTextInput.create -> id=" << id << " textType=" << args[4].i;
            rt.EmitLog(JniLogLevel::kInfo, oss.str());
            return MakeIntResult(id);
        });

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/ui/CTextInput",
        "destroy",
        "(I)Z",
        false,
        [bridge](JniRuntime&, jobject, const std::vector<jvalue>& args) {
            if (bridge == nullptr || args.empty()) {
                return MakeBoolResult(false);
            }
            return MakeBoolResult(bridge->DestroyTextInput(args[0].i));
        });

    // CTextInput setters
    RegisterTextInputByteArraySetter(runtime, bridge, "setPropertyText", &TextInputBridge::SetTextInputText);
    RegisterTextInputByteArraySetter(runtime, bridge, "setPropertyPlaceHolder", &TextInputBridge::SetTextInputPlaceHolder);

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/ui/CTextInput",
        "setPropertyFrame",
        "(I[I)Z",
        false,
        [bridge](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            if (bridge == nullptr || args.size() < 2 || args[1].l == nullptr) {
                return MakeBoolResult(false);
            }
            auto arr = reinterpret_cast<jintArray>(args[1].l);
            const jsize len = rt.Env()->functions->GetArrayLength(rt.Env(), arr);
            if (len < 4) {
                return MakeBoolResult(false);
            }
            jint frame[4]{};
            rt.Env()->functions->GetIntArrayRegion(rt.Env(), arr, 0, 4, frame);
            return MakeBoolResult(bridge->SetTextInputFrame(args[0].i, frame));
        });

    RegisterTextInputIntSetter(runtime, bridge, "setPropertyMaxTextLength", &TextInputBridge::SetTextInputMaxLength);
    RegisterTextInputIntSetter(runtime, bridge, "setPropertyTextAlignmentHorizontal", &TextInputBridge::SetTextInputAlignmentHorizontal);
    RegisterTextInputIntSetter(runtime, bridge, "setPropertyTextAlignmentVertical", &TextInputBridge::SetTextInputAlignmentVertical);
    RegisterTextInputIntSetter(runtime, bridge, "setPropertyTextColor", &TextInputBridge::SetTextInputTextColor);
    RegisterTextInputIntSetter(runtime, bridge, "setPropertyBackColor", &TextInputBridge::SetTextInputBackColor);
    RegisterTextInputIntSetter(runtime, bridge, "setPropertyKeyboardType", &TextInputBridge::SetTextInputKeyboardType);
    RegisterTextInputIntSetter(runtime, bridge, "setPropertyReturnKeyType", &TextInputBridge::SetTextInputReturnKeyType);
    RegisterTextInputIntSetter(runtime, bridge, "setPropertyTextSize", &TextInputBridge::SetTextInputTextSize);
    RegisterTextInputIntSetter(runtime, bridge, "setPropertyAutoCapitalizationType", &TextInputBridge::SetTextInputAutoCapType);

    RegisterTextInputBoolSetter(runtime, bridge, "setPropertySecure", &TextInputBridge::SetTextInputSecure);
    RegisterTextInputBoolSetter(runtime, bridge, "setPropertyFocus", &TextInputBridge::SetTextInputFocus);
    RegisterTextInputBoolSetter(runtime, bridge, "setPropertyKeyboardAlwaysShow", &TextInputBridge::SetTextInputKeyboardAlwaysShow);

    // CTextInput getters
    RegisterTextInputByteArrayGetter(
        runtime, bridge, "getPropertyText",
        [](const TextInputInstanceState& s) -> const std::string& { return s.text; });
    RegisterTextInputByteArrayGetter(
        runtime, bridge, "getPropertyPlaceHolder",
        [](const TextInputInstanceState& s) -> const std::string& { return s.placeholder; });

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/ui/CTextInput",
        "getPropertyFrame",
        "(I)[I",
        false,
        [bridge](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
            jvalue out{};
            if (bridge == nullptr || args.empty()) {
                return out;
            }
            const auto inst = bridge->GetTextInputInstance(args[0].i);
            if (!inst.has_value()) {
                return out;
            }
            jintArray arr = rt.Env()->functions->NewIntArray(rt.Env(), 4);
            if (arr != nullptr) {
                rt.Env()->functions->SetIntArrayRegion(rt.Env(), arr, 0, 4, inst->frame);
            }
            out.l = arr;
            return out;
        });

    RegisterTextInputIntGetter(runtime, bridge, "getPropertyTextLength", [](const TextInputInstanceState& s) {
        return TextInputBridge::Utf8CodePointCount(s.text);
    });
    RegisterTextInputIntGetter(runtime, bridge, "getPropertyTextBytes", [](const TextInputInstanceState& s) {
        return static_cast<jint>(s.text.size());
    });
    RegisterTextInputIntGetter(runtime, bridge, "getPropertyMaxTextLength", [](const TextInputInstanceState& s) {
        return s.maxLength;
    });
    RegisterTextInputIntGetter(runtime, bridge, "getPropertyTextAlignmentHorizontal", [](const TextInputInstanceState& s) {
        return s.alignHorizontal;
    });
    RegisterTextInputIntGetter(runtime, bridge, "getPropertyTextAlignmentVertical", [](const TextInputInstanceState& s) {
        return s.alignVertical;
    });
    RegisterTextInputIntGetter(runtime, bridge, "getPropertyTextColor", [](const TextInputInstanceState& s) {
        return s.textColor;
    });
    RegisterTextInputIntGetter(runtime, bridge, "getPropertyBackColor", [](const TextInputInstanceState& s) {
        return s.backColor;
    });
    RegisterTextInputIntGetter(runtime, bridge, "getPropertyKeyboardType", [](const TextInputInstanceState& s) {
        return s.keyboardType;
    });
    RegisterTextInputIntGetter(runtime, bridge, "getPropertyReturnKeyType", [](const TextInputInstanceState& s) {
        return s.returnKeyType;
    });
    RegisterTextInputIntGetter(runtime, bridge, "getPropertySecure", [](const TextInputInstanceState& s) {
        return s.secure ? 1 : 0;
    });
    RegisterTextInputIntGetter(runtime, bridge, "getPropertyFocus", [](const TextInputInstanceState& s) {
        return s.focused ? 1 : 0;
    });
    RegisterTextInputIntGetter(runtime, bridge, "getPropertyTextSize", [](const TextInputInstanceState& s) {
        return s.textSize;
    });
    RegisterTextInputIntGetter(runtime, bridge, "getPropertyAutoCapitalizationType", [](const TextInputInstanceState& s) {
        return s.autoCapType;
    });
    RegisterTextInputIntGetter(runtime, bridge, "getPropertyTextType", [](const TextInputInstanceState& s) {
        return s.textType;
    });
    RegisterTextInputIntGetter(runtime, bridge, "getPropertyKeyboardAlwaysShow", [](const TextInputInstanceState& s) {
        return s.keyboardAlwaysShow ? 1 : 0;
    });

    runtime.RegisterMethodHandler(
        "com/com2us/wrapper/ui/CTextInput",
        "requestReturnEventForcedly",
        "(I)I",
        false,
        [bridge](JniRuntime&, jobject, const std::vector<jvalue>& args) {
            if (bridge == nullptr || args.empty()) {
                return MakeIntResult(0);
            }
            return MakeIntResult(bridge->RequestTextInputReturnForcedly(args[0].i));
        });
}

} // namespace inotia4::bridge::jni_bridge
