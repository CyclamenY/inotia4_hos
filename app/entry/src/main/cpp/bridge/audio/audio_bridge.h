#ifndef INOTIA4_BRIDGE_AUDIO_AUDIO_BRIDGE_H_
#define INOTIA4_BRIDGE_AUDIO_AUDIO_BRIDGE_H_

#include <memory>

#include "bridge/audio/audio_stub.h"

namespace inotia4::bridge::audio {

// Attaches HarmonyOS HiLog (tag "Inotia4Audio") to a SilentAudioBackend.
void AttachAudioHilogLogger(SilentAudioBackend& backend);

// Creates a SilentAudioBackend pre-wired with HarmonyOS HiLog (lazy initialization, no ctor work).
std::unique_ptr<SilentAudioBackend> CreateHilogSilentAudioBackend();

// Creates an OhosAudioBackend (OggAudioBackend mixer + HarmonyOS OHAudio renderer)
// pre-wired with HarmonyOS HiLog (lazy initialization, no ctor work).
std::unique_ptr<IAudioBackend> CreateOhosAudioBackend();

} // namespace inotia4::bridge::audio

#endif // INOTIA4_BRIDGE_AUDIO_AUDIO_BRIDGE_H_
