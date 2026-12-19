#include "bridge/jni_bridge/jni_bridge.h"

#include <hilog/log.h>

#include <string>

// HarmonyOS HiLog NDK configuration: LOG_APP targets app logs, LOG_DOMAIN 0x0000 is the
// default subsystem domain, and `%{public}s` prevents HiLog from redacting runtime strings.
#undef LOG_DOMAIN
#undef LOG_TAG
#define LOG_DOMAIN 0x0000
#define LOG_TAG "Inotia4JNI"

namespace inotia4::bridge::jni_bridge {
namespace {

LogLevel ToHilogLevel(JniLogLevel level) {
    switch (level) {
        case JniLogLevel::kDebug: return LOG_DEBUG;
        case JniLogLevel::kInfo: return LOG_INFO;
        case JniLogLevel::kWarn: return LOG_WARN;
        case JniLogLevel::kError: return LOG_ERROR;
        default: return LOG_INFO;
    }
}

} // namespace

void AttachHilogLogger(JniRuntime& runtime) {
    runtime.SetLogCallback([](JniLogLevel level, std::string_view message) {
        const std::string text(message);
        OH_LOG_Print(LOG_APP, ToHilogLevel(level), LOG_DOMAIN, LOG_TAG, "%{public}s", text.c_str());
    });
}

std::unique_ptr<JniRuntime> CreateHilogJniRuntime() {
    auto runtime = std::make_unique<JniRuntime>();
    AttachHilogLogger(*runtime);
    return runtime;
}

} // namespace inotia4::bridge::jni_bridge
