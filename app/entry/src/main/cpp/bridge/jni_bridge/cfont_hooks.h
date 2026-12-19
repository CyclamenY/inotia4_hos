#ifndef INOTIA4_BRIDGE_JNI_BRIDGE_CFONT_HOOKS_H_
#define INOTIA4_BRIDGE_JNI_BRIDGE_CFONT_HOOKS_H_

#include <cstdint>
#include <memory>
#include <string_view>

#include "bridge/jni_bridge/jni_runtime.h"

namespace inotia4::bridge::jni_bridge {

// Abstract font metrics & rasterizer interface backing CFont / CSGLFont.
// Allows HarmonyOS NDK OH_Drawing implementation in `inotia4_shell` while keeping
// `inotia4_core` and host GoogleTest targets free of NDK dependencies.
class IFontRasterizer {
public:
    virtual ~IFontRasterizer() = default;

    virtual int32_t LineHeight(int32_t fontSize) const = 0;
    virtual int32_t MeasureWidth(std::string_view utf8, int32_t fontSize) const = 0;
    virtual void MeasureInRect(
        std::string_view utf8,
        int32_t fontSize,
        int32_t rectWidth,
        int32_t rectHeight,
        int32_t* outWidth,
        int32_t* outHeight) const = 0;

    // Rasterizes single-line text into `pixelBuf` with row stride == drawnWidth.
    // Pixels must store alpha in byte 3 ((alpha << 24) | 0x00FFFFFF).
    // Returns drawnWidth (clamped to bufWidth).
    virtual int32_t RenderText(
        std::string_view utf8,
        int32_t fontSize,
        int32_t* pixelBuf,
        int32_t bufWidth,
        int32_t bufHeight,
        int32_t* outHeight = nullptr) const = 0;

    // Rasterizes wrapped text into `pixelBuf` with row stride == min(rectWidth, bufWidth).
    // `align`: 0 = left, 1 = right, 2 = center.
    // Returns drawnHeight.
    virtual int32_t RenderTextInRect(
        std::string_view utf8,
        int32_t fontSize,
        int32_t rectWidth,
        int32_t rectHeight,
        int32_t align,
        int32_t* pixelBuf,
        int32_t bufWidth,
        int32_t bufHeight) const = 0;
};

// Pure C++ bitmap font metrics & ARGB8888 rasterizer (ASCII 5x7 fallback).
// Writes pixels with alpha in byte 3 (0xFF000000..0xFFFFFFFF) matching
// SGL_RenderFontToAlphaImage / SGL_RenderFontToAlphaImageInRect.
class BitmapFontRenderer {
public:
    static int32_t LineHeight(int32_t fontSize);
    static int32_t MeasureWidth(std::string_view utf8, int32_t fontSize);
    static void MeasureInRect(
        std::string_view utf8,
        int32_t fontSize,
        int32_t rectWidth,
        int32_t rectHeight,
        int32_t* outWidth,
        int32_t* outHeight);

    static int32_t RenderText(
        std::string_view utf8,
        int32_t fontSize,
        int32_t* pixelBuf,
        int32_t bufWidth,
        int32_t bufHeight,
        int32_t* outHeight = nullptr);

    static int32_t RenderTextInRect(
        std::string_view utf8,
        int32_t fontSize,
        int32_t rectWidth,
        int32_t rectHeight,
        int32_t align,
        int32_t* pixelBuf,
        int32_t bufWidth,
        int32_t bufHeight);
};

std::shared_ptr<IFontRasterizer> CreateBitmapFontRasterizer();

// Packs 32-bit RGBA/BGRA bitmap pixels (alpha in byte 3) into `dstPixels`
// with row stride == `dstWidth`, storing `(alpha << 24) | 0x00FFFFFF` (or 0 when alpha==0).
void PackRgbaAlphaToFontPixels(
    const uint8_t* srcRgba,
    int32_t srcWidth,
    int32_t srcHeight,
    int32_t srcRowBytes,
    int32_t* dstPixels,
    int32_t dstWidth,
    int32_t dstHeight);

// Registers CFont and CSGLFont JNI handlers on `runtime`, writing rasterized glyphs
// into the shared `fontBufGlobal` jintArray passed to CFont.nativeFontInitialize.
// Uses `rasterizer` when provided, otherwise falls back to CreateBitmapFontRasterizer().
void RegisterCFontHooks(
    JniRuntime& runtime,
    jobject fontBufGlobal,
    int32_t bufWidth,
    int32_t bufHeight,
    std::shared_ptr<IFontRasterizer> rasterizer = nullptr);

} // namespace inotia4::bridge::jni_bridge

#endif // INOTIA4_BRIDGE_JNI_BRIDGE_CFONT_HOOKS_H_
