#include "bridge/audio/audio_bridge.h"

#include <hilog/log.h>

#include <string>

#include "bridge/audio/ohos_audio_backend.h"

// HarmonyOS HiLog NDK configuration: LOG_APP targets app logs and `%{public}s` avoids
// privacy redaction on asset track paths for silent audio diagnostics.
#undef LOG_DOMAIN
#undef LOG_TAG
#define LOG_DOMAIN 0x0000
#define LOG_TAG "Inotia4Audio"

namespace inotia4::bridge::audio {

void AttachAudioHilogLogger(SilentAudioBackend& backend) {
    backend.SetLogCallback([](std::string_view message) {
        const std::string text(message);
        OH_LOG_INFO(LOG_APP, "%{public}s", text.c_str());
    });
}

std::unique_ptr<SilentAudioBackend> CreateHilogSilentAudioBackend() {
    auto backend = std::make_unique<SilentAudioBackend>();
    AttachAudioHilogLogger(*backend);
    return backend;
}

std::unique_ptr<IAudioBackend> CreateOhosAudioBackend() {
    auto backend = std::make_unique<OhosAudioBackend>();
    backend->SetLogCallback([](std::string_view message) {
        const std::string text(message);
        OH_LOG_INFO(LOG_APP, "%{public}s", text.c_str());
    });
    return backend;
}

} // namespace inotia4::bridge::audio
