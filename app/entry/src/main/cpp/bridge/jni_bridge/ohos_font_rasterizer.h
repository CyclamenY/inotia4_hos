#ifndef INOTIA4_BRIDGE_JNI_BRIDGE_OHOS_FONT_RASTERIZER_H_
#define INOTIA4_BRIDGE_JNI_BRIDGE_OHOS_FONT_RASTERIZER_H_

#include <memory>

#include "bridge/jni_bridge/cfont_hooks.h"

namespace inotia4::bridge::jni_bridge {

// Creates an OH_Drawing-backed IFontRasterizer using HarmonyOS system CJK/Latin fonts.
std::shared_ptr<IFontRasterizer> CreateOhosFontRasterizer();

} // namespace inotia4::bridge::jni_bridge

#endif // INOTIA4_BRIDGE_JNI_BRIDGE_OHOS_FONT_RASTERIZER_H_
