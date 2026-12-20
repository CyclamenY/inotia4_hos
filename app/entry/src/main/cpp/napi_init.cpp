#include "bridge/bionic_compat/bionic_compat.h"
#include "bridge/gles_shim/gles_shim.h"
#include "bridge/loader/elf_loader.h"
#include "bridge/loader/symbol_router.h"
#include "bridge/jni_bridge/platform_hooks.h"
#include "bridge/jni_bridge/text_input_hooks.h"
#include "render/egl_renderer.h"
#include "runtime/event_ring_buffer.h"
#include "runtime/game_runtime_host.h"

#include <ace/xcomponent/native_interface_xcomponent.h>
#include <hilog/log.h>
#include <napi/native_api.h>
#include <sys/mman.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <sstream>
#include <string>

#undef LOG_DOMAIN
#undef LOG_TAG
#define LOG_DOMAIN 0x0000
#define LOG_TAG "Inotia4NAPI"

namespace {

constexpr char kShellVersion[] = "0.2.0";

std::mutex g_rendererMutex;
inotia4::runtime::GameRuntimeHost g_runtimeHost;
inotia4::render::EglRenderer g_renderer;

std::string ReadNapiString(napi_env env, napi_value value) {
    size_t len = 0;
    if (napi_get_value_string_utf8(env, value, nullptr, 0, &len) != napi_ok) {
        return {};
    }
    std::string out(len, '\0');
    if (len > 0) {
        napi_get_value_string_utf8(env, value, out.data(), len + 1, &len);
    }
    return out;
}

std::string ProbeExecMem() {
    constexpr size_t kPageSize = 4096;
    void* mem = mmap(nullptr, kPageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) {
        return std::string("execmem=FAIL(mmap: ") + std::strerror(errno) + ")";
    }
    int rc = mprotect(mem, kPageSize, PROT_READ | PROT_EXEC);
    int savedErrno = errno;
    munmap(mem, kPageSize);
    if (rc != 0) {
        return std::string("execmem=FAIL(mprotect RX: ") + std::strerror(savedErrno) + ")";
    }
    return "execmem=OK(RW->RX)";
}

napi_value ProbeLibgame(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1]{};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string path;
    if (argc >= 1) {
        path = ReadNapiString(env, args[0]);
    }

    std::ostringstream report;
    report << ProbeExecMem();

    if (path.empty()) {
        report << "\nlibgame=SKIP(empty path)";
    } else {
        inotia4::bridge::loader::SymbolRouter router;
        inotia4::bridge::gles_shim::RegisterGlesShimSymbols(router);
        inotia4::bridge::bionic_compat::RegisterBionicCompatSymbols(router);
        router.SetSystemFallback(&inotia4::bridge::loader::ResolveSystemSymbolDefault);

        inotia4::bridge::loader::ElfLoader loader;
        std::string error;
        if (!loader.LoadFromFile(path, router, &error)) {
            report << "\nlibgame=FAIL(" << error << ")";
        } else {
            void* jniOnLoad = loader.FindSymbol("JNI_OnLoad");
            report << "\nlibgame=OK base=0x" << std::hex << loader.BaseAddress()
                   << " span=0x" << loader.MappedSize() << std::dec
                   << " glesShim=58"
                   << "\nJNI_OnLoad=" << (jniOnLoad != nullptr ? "FOUND" : "MISSING")
                   << " addr=" << jniOnLoad;
        }
    }

    const std::string out = report.str();
    OH_LOG_INFO(LOG_APP, "Loader probe result:\n%{public}s", out.c_str());

    napi_value result = nullptr;
    napi_create_string_utf8(env, out.c_str(), out.size(), &result);
    return result;
}

const char* TouchTypeToString(OH_NativeXComponent_TouchEventType type) {
    switch (type) {
        case OH_NATIVEXCOMPONENT_DOWN:
            return "DOWN";
        case OH_NATIVEXCOMPONENT_UP:
            return "UP";
        case OH_NATIVEXCOMPONENT_MOVE:
            return "MOVE";
        case OH_NATIVEXCOMPONENT_CANCEL:
            return "CANCEL";
        default:
            return "UNKNOWN";
    }
}

bool MapTouchType(
    OH_NativeXComponent_TouchEventType type,
    inotia4::runtime::TouchAction* outAction) {
    switch (type) {
        case OH_NATIVEXCOMPONENT_DOWN:
            *outAction = inotia4::runtime::TouchAction::kDown;
            return true;
        case OH_NATIVEXCOMPONENT_MOVE:
            *outAction = inotia4::runtime::TouchAction::kMove;
            return true;
        case OH_NATIVEXCOMPONENT_UP:
        case OH_NATIVEXCOMPONENT_CANCEL:
            *outAction = inotia4::runtime::TouchAction::kUp;
            return true;
        default:
            return false;
    }
}

void OnSurfaceCreatedCB(OH_NativeXComponent* component, void* window) {
    uint64_t width = 0;
    uint64_t height = 0;
    OH_NativeXComponent_GetXComponentSize(component, window, &width, &height);
    OH_LOG_INFO(LOG_APP, "OnSurfaceCreated: %{public}llu x %{public}llu",
                static_cast<unsigned long long>(width),
                static_cast<unsigned long long>(height));

    std::lock_guard<std::mutex> lock(g_rendererMutex);
    g_renderer.SetRuntimeHost(&g_runtimeHost);
    g_renderer.Initialize(window, static_cast<int32_t>(width), static_cast<int32_t>(height));
}

void OnSurfaceChangedCB(OH_NativeXComponent* component, void* window) {
    uint64_t width = 0;
    uint64_t height = 0;
    OH_NativeXComponent_GetXComponentSize(component, window, &width, &height);
    OH_LOG_INFO(LOG_APP, "OnSurfaceChanged: %{public}llu x %{public}llu",
                static_cast<unsigned long long>(width),
                static_cast<unsigned long long>(height));

    std::lock_guard<std::mutex> lock(g_rendererMutex);
    g_renderer.Resize(static_cast<int32_t>(width), static_cast<int32_t>(height));
}

void OnSurfaceDestroyedCB(OH_NativeXComponent* /*component*/, void* /*window*/) {
    OH_LOG_INFO(LOG_APP, "OnSurfaceDestroyed");
    std::lock_guard<std::mutex> lock(g_rendererMutex);
    g_renderer.DestroySurface();
}

void PushTouchPoint(
    inotia4::runtime::TouchAction action,
    float fx,
    float fy,
    int32_t pointerId,
    uint8_t pointerCount) {
    g_runtimeHost.PushTouchEvent(
        action,
        static_cast<int32_t>(std::lround(fx)),
        static_cast<int32_t>(std::lround(fy)),
        static_cast<uint8_t>(pointerId & 0xFF),
        pointerCount);
}

void DispatchTouchEventCB(OH_NativeXComponent* component, void* window) {
    OH_NativeXComponent_TouchEvent touchEvent{};
    const int32_t ret = OH_NativeXComponent_GetTouchEvent(component, window, &touchEvent);
    if (ret != OH_NATIVEXCOMPONENT_RESULT_SUCCESS) {
        OH_LOG_WARN(LOG_APP, "OH_NativeXComponent_GetTouchEvent failed: %{public}d", ret);
        return;
    }

    inotia4::runtime::TouchAction action = inotia4::runtime::TouchAction::kDown;
    if (MapTouchType(touchEvent.type, &action)) {
        const uint32_t count = std::min<uint32_t>(
            touchEvent.numPoints,
            static_cast<uint32_t>(OH_NATIVE_XCOMPONENT_MAX_TOUCH_POINTS_NUMBER));
        if (count <= 1u) {
            PushTouchPoint(action, touchEvent.x, touchEvent.y, touchEvent.id, 1u);
        } else {
            const uint8_t ptrCount = static_cast<uint8_t>(std::clamp<uint32_t>(count, 2u, 255u));
            bool pushedAny = false;
            for (uint32_t i = 0; i < count; ++i) {
                const OH_NativeXComponent_TouchPoint& pt = touchEvent.touchPoints[i];
                if (touchEvent.type == OH_NATIVEXCOMPONENT_MOVE) {
                    if (pt.isPressed || pt.type == OH_NATIVEXCOMPONENT_MOVE) {
                        PushTouchPoint(inotia4::runtime::TouchAction::kMove, pt.x, pt.y, pt.id, ptrCount);
                        pushedAny = true;
                    }
                } else if (pt.type == touchEvent.type || pt.id == touchEvent.id) {
                    PushTouchPoint(action, pt.x, pt.y, pt.id, ptrCount);
                    pushedAny = true;
                }
            }
            if (!pushedAny) {
                PushTouchPoint(action, touchEvent.x, touchEvent.y, touchEvent.id, ptrCount);
            }
        }
    }

    if (touchEvent.type != OH_NATIVEXCOMPONENT_MOVE) {
        OH_LOG_INFO(LOG_APP,
                    "Native touch %{public}s id=%{public}d pos=(%{public}.1f, %{public}.1f) numPoints=%{public}u",
                    TouchTypeToString(touchEvent.type),
                    touchEvent.id,
                    touchEvent.x,
                    touchEvent.y,
                    touchEvent.numPoints);
    }

    std::lock_guard<std::mutex> lock(g_rendererMutex);
    g_renderer.UpdateTouchColor(touchEvent.x, touchEvent.y);
}

OH_NativeXComponent_Callback g_xcomponentCallback = {
    OnSurfaceCreatedCB,
    OnSurfaceChangedCB,
    OnSurfaceDestroyedCB,
    DispatchTouchEventCB,
};

napi_value GetShellVersion(napi_env env, napi_callback_info /*info*/) {
    napi_value result = nullptr;
    napi_create_string_utf8(env, kShellVersion, sizeof(kShellVersion) - 1, &result);
    return result;
}

napi_value SetClearColor(napi_env env, napi_callback_info info) {
    size_t argc = 4;
    napi_value args[4]{};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    if (argc < 4) {
        return nullptr;
    }

    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
    double a = 1.0;
    napi_get_value_double(env, args[0], &r);
    napi_get_value_double(env, args[1], &g);
    napi_get_value_double(env, args[2], &b);
    napi_get_value_double(env, args[3], &a);

    std::lock_guard<std::mutex> lock(g_rendererMutex);
    g_renderer.SetClearColor(
        static_cast<float>(r),
        static_cast<float>(g),
        static_cast<float>(b),
        static_cast<float>(a));
    return nullptr;
}

napi_value ConfigureRuntime(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2]{};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    if (argc < 1) {
        return nullptr;
    }

    std::string filesDir = ReadNapiString(env, args[0]);
    std::string packageName = (argc >= 2) ? ReadNapiString(env, args[1]) : std::string{};
    g_runtimeHost.ConfigurePaths(std::move(filesDir), std::move(packageName));

    std::lock_guard<std::mutex> lock(g_rendererMutex);
    g_renderer.SetRuntimeHost(&g_runtimeHost);
    if (g_renderer.IsInitialized()) {
        g_renderer.RequestGameStart();
    }
    return nullptr;
}

napi_value OnAppForeground(napi_env /*env*/, napi_callback_info /*info*/) {
    std::lock_guard<std::mutex> lock(g_rendererMutex);
    g_renderer.Resume();
    return nullptr;
}

napi_value OnAppBackground(napi_env /*env*/, napi_callback_info /*info*/) {
    std::lock_guard<std::mutex> lock(g_rendererMutex);
    g_renderer.Pause();
    return nullptr;
}

napi_value OnAppDestroy(napi_env /*env*/, napi_callback_info /*info*/) {
    std::lock_guard<std::mutex> lock(g_rendererMutex);
    g_renderer.Shutdown();
    return nullptr;
}

napi_value GetRuntimeStatus(napi_env env, napi_callback_info /*info*/) {
    const std::string status = g_runtimeHost.StatusSummary();
    napi_value result = nullptr;
    napi_create_string_utf8(env, status.c_str(), status.size(), &result);
    return result;
}

napi_value CreateNapiBool(napi_env env, bool value) {
    napi_value result = nullptr;
    napi_get_boolean(env, value, &result);
    return result;
}

napi_value CreateNapiInt32(napi_env env, int32_t value) {
    napi_value result = nullptr;
    napi_create_int32(env, value, &result);
    return result;
}

napi_value SetTextureFilterMode(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1]{};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    if (argc < 1) {
        return nullptr;
    }
    int32_t rawMode = 0;
    if (napi_get_value_int32(env, args[0], &rawMode) != napi_ok) {
        return nullptr;
    }
    const auto mode = inotia4::bridge::gles_shim::ClampTextureFilterMode(rawMode);
    inotia4::bridge::gles_shim::SetTextureFilterMode(mode);
    inotia4::bridge::gles_shim::MarkFrameDirty();
    const auto effective = inotia4::bridge::gles_shim::GetEffectiveTextureFilterMode();
    OH_LOG_INFO(LOG_APP,
                "Texture filter changed: requested=%{public}s effective=%{public}s gles=%{public}d.0",
                inotia4::bridge::gles_shim::TextureFilterModeName(mode),
                inotia4::bridge::gles_shim::TextureFilterModeName(effective),
                inotia4::bridge::gles_shim::GetActiveGlesMajorVersion());
    return nullptr;
}

napi_value GetTextureFilterMode(napi_env env, napi_callback_info /*info*/) {
    return CreateNapiInt32(
        env, static_cast<int32_t>(inotia4::bridge::gles_shim::GetTextureFilterMode()));
}

napi_value GetEffectiveTextureFilterMode(napi_env env, napi_callback_info /*info*/) {
    return CreateNapiInt32(
        env, static_cast<int32_t>(inotia4::bridge::gles_shim::GetEffectiveTextureFilterMode()));
}

napi_value GetGlesMajorVersion(napi_env env, napi_callback_info /*info*/) {
    int32_t major = inotia4::bridge::gles_shim::GetActiveGlesMajorVersion();
    if (major == 0) {
        std::lock_guard<std::mutex> lock(g_rendererMutex);
        major = g_renderer.GlesMajorVersion();
    }
    return CreateNapiInt32(env, major);
}

napi_value SetStaticAtlasSharpness(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1]{};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    if (argc < 1) {
        return nullptr;
    }
    double rawSharpness = inotia4::bridge::gles_shim::kDefaultStaticAtlasSharpness;
    if (napi_get_value_double(env, args[0], &rawSharpness) != napi_ok) {
        return nullptr;
    }
    const float clamped = inotia4::bridge::gles_shim::ClampStaticAtlasSharpness(
        static_cast<float>(rawSharpness));
    inotia4::bridge::gles_shim::SetStaticAtlasSharpness(clamped);
    inotia4::bridge::gles_shim::MarkFrameDirty();
    return nullptr;
}

napi_value GetStaticAtlasSharpness(napi_env env, napi_callback_info /*info*/) {
    napi_value result = nullptr;
    napi_create_double(
        env, static_cast<double>(inotia4::bridge::gles_shim::GetStaticAtlasSharpness()), &result);
    return result;
}

napi_value SetSharpBilinearEnabled(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1]{};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    if (argc < 1) {
        return nullptr;
    }
    bool enabled = true;
    if (napi_get_value_bool(env, args[0], &enabled) != napi_ok) {
        return nullptr;
    }
    inotia4::bridge::gles_shim::SetSharpBilinearEnabled(enabled);
    inotia4::bridge::gles_shim::MarkFrameDirty();
    OH_LOG_INFO(LOG_APP, "Sharp-Bilinear enabled=%{public}s", enabled ? "true" : "false");
    return nullptr;
}

napi_value IsSharpBilinearEnabled(napi_env env, napi_callback_info /*info*/) {
    return CreateNapiBool(env, inotia4::bridge::gles_shim::IsSharpBilinearEnabled());
}

napi_value CreateNapiString(napi_env env, const std::string& text) {
    napi_value result = nullptr;
    napi_create_string_utf8(env, text.c_str(), text.size(), &result);
    return result;
}

napi_value PollTextInputRequest(napi_env env, napi_callback_info /*info*/) {
    const auto snapshot = g_runtimeHost.CurrentTextInputRequest();
    return CreateNapiString(
        env,
        inotia4::bridge::jni_bridge::TextInputBridge::FormatRequestSnapshotJson(snapshot));
}

napi_value SubmitTextInputResult(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value args[3]{};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    bool accepted = false;
    if (argc >= 2) {
        double requestIdDouble = 0.0;
        bool confirmed = false;
        if (napi_get_value_double(env, args[0], &requestIdDouble) == napi_ok &&
            napi_get_value_bool(env, args[1], &confirmed) == napi_ok &&
            std::isfinite(requestIdDouble) &&
            requestIdDouble >= 0.0) {
            const std::string utf8Text =
                (argc >= 3) ? ReadNapiString(env, args[2]) : std::string{};
            accepted = g_runtimeHost.SubmitTextInputResult(
                static_cast<uint64_t>(requestIdDouble),
                confirmed,
                utf8Text);
        }
    }

    return CreateNapiBool(env, accepted);
}

napi_value SetSafeInsets(napi_env env, napi_callback_info info) {
    size_t argc = 4;
    napi_value args[4]{};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    if (argc < 4) {
        return nullptr;
    }
    int32_t vals[4]{};
    for (size_t i = 0; i < 4; ++i) {
        double d = 0.0;
        if (napi_get_value_double(env, args[i], &d) == napi_ok && std::isfinite(d)) {
            vals[i] = static_cast<int32_t>(std::lround(d));
        }
    }
    g_runtimeHost.SetSafeInsets(
        inotia4::runtime::SafeInsets{vals[0], vals[1], vals[2], vals[3]});
    return nullptr;
}

napi_value SetPlayControlOffsets(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value args[3]{};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    if (argc < 2) {
        return nullptr;
    }
    double sideRatio = 0.0;
    double liftRatio = 0.0;
    int32_t presetRaw = 0;
    if (napi_get_value_double(env, args[0], &sideRatio) != napi_ok || !std::isfinite(sideRatio)) {
        sideRatio = 0.0;
    }
    if (napi_get_value_double(env, args[1], &liftRatio) != napi_ok || !std::isfinite(liftRatio)) {
        liftRatio = 0.0;
    }
    if (argc >= 3) {
        napi_get_value_int32(env, args[2], &presetRaw);
    }
    const auto preset = (presetRaw == static_cast<int32_t>(inotia4::runtime::PlayControlLayoutPreset::kGenshinArc))
                            ? inotia4::runtime::PlayControlLayoutPreset::kGenshinArc
                            : inotia4::runtime::PlayControlLayoutPreset::kOffset;
    g_runtimeHost.SetPlayControlOffsets(inotia4::runtime::PlayControlOffsets{
        static_cast<float>(sideRatio),
        static_cast<float>(liftRatio),
        preset,
    });
    return nullptr;
}

napi_value PushBackKeyEvent(napi_env env, napi_callback_info /*info*/) {
    return CreateNapiBool(env, g_runtimeHost.PushBackKeyEvent());
}

napi_value PollExitPrompt(napi_env env, napi_callback_info /*info*/) {
    const auto snapshot = g_runtimeHost.CurrentExitPrompt();
    return CreateNapiString(
        env,
        inotia4::bridge::jni_bridge::ExitPromptBridge::FormatPromptSnapshotJson(snapshot));
}

napi_value SubmitExitPromptResult(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2]{};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    bool accepted = false;
    if (argc >= 2) {
        double requestIdDouble = 0.0;
        bool confirmed = false;
        if (napi_get_value_double(env, args[0], &requestIdDouble) == napi_ok &&
            napi_get_value_bool(env, args[1], &confirmed) == napi_ok &&
            std::isfinite(requestIdDouble) &&
            requestIdDouble >= 0.0) {
            accepted = g_runtimeHost.SubmitExitPromptResult(
                static_cast<uint64_t>(requestIdDouble),
                confirmed);
        }
    }
    return CreateNapiBool(env, accepted);
}

void TryRegisterXComponent(napi_env env, napi_value exports) {
    bool hasXComponent = false;
    if (napi_has_named_property(env, exports, OH_NATIVE_XCOMPONENT_OBJ, &hasXComponent) != napi_ok ||
        !hasXComponent) {
        // Normal ArkTS module import (without XComponent libraryname) hits this path.
        return;
    }

    napi_value exportInstance = nullptr;
    if (napi_get_named_property(env, exports, OH_NATIVE_XCOMPONENT_OBJ, &exportInstance) != napi_ok) {
        return;
    }

    OH_NativeXComponent* nativeXComponent = nullptr;
    if (napi_unwrap(env, exportInstance, reinterpret_cast<void**>(&nativeXComponent)) != napi_ok ||
        nativeXComponent == nullptr) {
        return;
    }

    char idBuf[OH_XCOMPONENT_ID_LEN_MAX + 1] = {};
    uint64_t idLen = OH_XCOMPONENT_ID_LEN_MAX + 1;
    OH_NativeXComponent_GetXComponentId(nativeXComponent, idBuf, &idLen);
    OH_NativeXComponent_RegisterCallback(nativeXComponent, &g_xcomponentCallback);
    OH_LOG_INFO(LOG_APP, "Registered OH_NativeXComponent callbacks for id=%{public}s", idBuf);
}

EXTERN_C_START
static napi_value Init(napi_env env, napi_value exports) {
    const napi_property_descriptor desc[] = {
        {"getShellVersion", nullptr, GetShellVersion, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setClearColor", nullptr, SetClearColor, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"probeLibgame", nullptr, ProbeLibgame, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"configureRuntime", nullptr, ConfigureRuntime, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"onAppForeground", nullptr, OnAppForeground, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"onAppBackground", nullptr, OnAppBackground, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"onAppDestroy", nullptr, OnAppDestroy, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"getRuntimeStatus", nullptr, GetRuntimeStatus, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setSharpBilinearEnabled", nullptr, SetSharpBilinearEnabled, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"isSharpBilinearEnabled", nullptr, IsSharpBilinearEnabled, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setTextureFilterMode", nullptr, SetTextureFilterMode, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"getTextureFilterMode", nullptr, GetTextureFilterMode, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"getEffectiveTextureFilterMode", nullptr, GetEffectiveTextureFilterMode, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"getGlesMajorVersion", nullptr, GetGlesMajorVersion, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setStaticAtlasSharpness", nullptr, SetStaticAtlasSharpness, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"getStaticAtlasSharpness", nullptr, GetStaticAtlasSharpness, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"pollTextInputRequest", nullptr, PollTextInputRequest, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"submitTextInputResult", nullptr, SubmitTextInputResult, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setSafeInsets", nullptr, SetSafeInsets, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setPlayControlOffsets", nullptr, SetPlayControlOffsets, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"pushBackKeyEvent", nullptr, PushBackKeyEvent, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"pollExitPrompt", nullptr, PollExitPrompt, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"submitExitPromptResult", nullptr, SubmitExitPromptResult, nullptr, nullptr, nullptr, napi_default, nullptr},
    };
    napi_define_properties(env, exports, sizeof(desc) / sizeof(desc[0]), desc);

    // Keep module init lightweight: only register callbacks, defer EGL setup to OnSurfaceCreated.
    TryRegisterXComponent(env, exports);
    return exports;
}
EXTERN_C_END

napi_module g_inotia4ShellModule = {
    1,
    0,
    nullptr,
    Init,
    "inotia4_shell",
    nullptr,
    {nullptr},
};

} // namespace

extern "C" __attribute__((constructor)) void RegisterInotia4ShellModule(void) {
    napi_module_register(&g_inotia4ShellModule);
}
