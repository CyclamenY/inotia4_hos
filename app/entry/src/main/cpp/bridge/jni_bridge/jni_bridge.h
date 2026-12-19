#ifndef INOTIA4_BRIDGE_JNI_BRIDGE_JNI_BRIDGE_H_
#define INOTIA4_BRIDGE_JNI_BRIDGE_JNI_BRIDGE_H_

#include <memory>

#include "bridge/jni_bridge/jni_runtime.h"

namespace inotia4::bridge::jni_bridge {

// Attaches HarmonyOS HiLog (tag "Inotia4JNI") as the log sink for `runtime`.
// Safe to call lazily at runtime; performs zero heavy work on library load.
void AttachHilogLogger(JniRuntime& runtime);

// Creates a JniRuntime pre-wired with HarmonyOS HiLog so unimplemented
// FindClass/Get*MethodID/Call*Method* calls log class, method, and signature by default.
std::unique_ptr<JniRuntime> CreateHilogJniRuntime();

} // namespace inotia4::bridge::jni_bridge

#endif // INOTIA4_BRIDGE_JNI_BRIDGE_JNI_BRIDGE_H_
