#include "bridge/jni_bridge/ohos_font_rasterizer.h"

#include <native_drawing/drawing_bitmap.h>
#include <native_drawing/drawing_canvas.h>
#include <native_drawing/drawing_font_collection.h>
#include <native_drawing/drawing_text_typography.h>
#include <native_drawing/drawing_types.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <mutex>
#include <string>
#include <vector>

namespace inotia4::bridge::jni_bridge {
namespace {

struct TypographyDeleter {
    void operator()(OH_Drawing_Typography* p) const {
        if (p != nullptr) OH_Drawing_DestroyTypography(p);
    }
};
struct BitmapDeleter {
    void operator()(OH_Drawing_Bitmap* p) const {
        if (p != nullptr) OH_Drawing_BitmapDestroy(p);
    }
};
struct CanvasDeleter {
    void operator()(OH_Drawing_Canvas* p) const {
        if (p != nullptr) OH_Drawing_CanvasDestroy(p);
    }
};

using TypographyPtr = std::unique_ptr<OH_Drawing_Typography, TypographyDeleter>;
using BitmapPtr = std::unique_ptr<OH_Drawing_Bitmap, BitmapDeleter>;
using CanvasPtr = std::unique_ptr<OH_Drawing_Canvas, CanvasDeleter>;

int32_t NormalizeSize(int32_t fontSize) {
    return std::max<int32_t>(fontSize, 8);
}

OH_Drawing_TextAlign MapTextAlign(int32_t align) {
    switch (align) {
        case 1: return TEXT_ALIGN_RIGHT;
        case 2: return TEXT_ALIGN_CENTER;
        default: return TEXT_ALIGN_LEFT;
    }
}

// HarmonyOS NDK Drawing notes:
// - OH_Drawing_FontCollection discovers and caches system/fallback fonts (CJK, Latin, symbols).
// - OH_Drawing_Typography performs Unicode shaping and line-wrapping against a layout maxWidth.
// - OH_Drawing_BitmapCreateFromPixels binds caller-owned RGBA_8888 premultiplied memory to an
//   OH_Drawing_Canvas for CPU rasterization without extra GPU readback.
constexpr double kUnconstrainedLayoutWidth = 100000.0;

double ExtractSingleLineWidth(OH_Drawing_Typography* typo) {
    return std::max(
        OH_Drawing_TypographyGetLongestLine(typo),
        OH_Drawing_TypographyGetMaxIntrinsicWidth(typo));
}

class OhosFontRasterizer final : public IFontRasterizer {
public:
    OhosFontRasterizer()
        : fontCollection_(OH_Drawing_CreateSharedFontCollection()) {}

    ~OhosFontRasterizer() override {
        if (fontCollection_ != nullptr) {
            OH_Drawing_DestroyFontCollection(fontCollection_);
            fontCollection_ = nullptr;
        }
    }

    OhosFontRasterizer(const OhosFontRasterizer&) = delete;
    OhosFontRasterizer& operator=(const OhosFontRasterizer&) = delete;

    // Matches libgame.so SGL_RenderFontToAlphaImage's hardcoded (int)(fontSize * 1.3f) row count.
    int32_t LineHeight(int32_t fontSize) const override {
        return BitmapFontRenderer::LineHeight(fontSize);
    }

    int32_t MeasureWidth(std::string_view utf8, int32_t fontSize) const override {
        if (utf8.empty()) {
            return 1;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        TypographyPtr typo = BuildTypographyLocked(utf8, fontSize, kUnconstrainedLayoutWidth, 0);
        if (!typo) {
            return BitmapFontRenderer::MeasureWidth(utf8, fontSize);
        }
        return std::max<int32_t>(
            1, static_cast<int32_t>(std::ceil(ExtractSingleLineWidth(typo.get()))));
    }

    void MeasureInRect(
        std::string_view utf8,
        int32_t fontSize,
        int32_t rectWidth,
        int32_t rectHeight,
        int32_t* outWidth,
        int32_t* outHeight) const override {
        std::lock_guard<std::mutex> lock(mutex_);
        const double layoutW =
            rectWidth > 0 ? static_cast<double>(rectWidth) : kUnconstrainedLayoutWidth;
        TypographyPtr typo = BuildTypographyLocked(utf8, fontSize, layoutW, 0);
        if (!typo) {
            BitmapFontRenderer::MeasureInRect(
                utf8, fontSize, rectWidth, rectHeight, outWidth, outHeight);
            return;
        }
        int32_t w = std::max<int32_t>(
            1, static_cast<int32_t>(std::ceil(OH_Drawing_TypographyGetLongestLine(typo.get()))));
        if (rectWidth > 0) {
            w = std::min(w, rectWidth);
        }
        int32_t h = std::max<int32_t>(
            1, static_cast<int32_t>(std::ceil(OH_Drawing_TypographyGetHeight(typo.get()))));
        if (rectHeight > 0) {
            h = std::min(h, rectHeight);
        }
        if (outWidth != nullptr) *outWidth = w;
        if (outHeight != nullptr) *outHeight = h;
    }

    int32_t RenderText(
        std::string_view utf8,
        int32_t fontSize,
        int32_t* pixelBuf,
        int32_t bufWidth,
        int32_t bufHeight,
        int32_t* outHeight) const override {
        const int32_t lineH = std::clamp(LineHeight(fontSize), 1, std::max<int32_t>(bufHeight, 1));
        if (outHeight != nullptr) {
            *outHeight = lineH;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        TypographyPtr typo = BuildTypographyLocked(utf8, fontSize, kUnconstrainedLayoutWidth, 0);
        if (!typo) {
            return BitmapFontRenderer::RenderText(
                utf8, fontSize, pixelBuf, bufWidth, bufHeight, outHeight);
        }
        const double rawW = utf8.empty() ? 1.0 : ExtractSingleLineWidth(typo.get());
        const int32_t measuredW = std::max<int32_t>(1, static_cast<int32_t>(std::ceil(rawW)));
        const int32_t drawnW = std::clamp(measuredW, 1, std::max<int32_t>(bufWidth, 1));
        if (pixelBuf == nullptr || bufWidth <= 0 || bufHeight <= 0) {
            return drawnW;
        }
        const double typoH = OH_Drawing_TypographyGetHeight(typo.get());
        const double yOffset = (typoH < static_cast<double>(lineH))
            ? std::floor((static_cast<double>(lineH) - typoH) * 0.5)
            : 0.0;
        PaintTypographyToFontBufLocked(typo.get(), drawnW, lineH, yOffset, pixelBuf);
        return drawnW;
    }

    int32_t RenderTextInRect(
        std::string_view utf8,
        int32_t fontSize,
        int32_t rectWidth,
        int32_t rectHeight,
        int32_t align,
        int32_t* pixelBuf,
        int32_t bufWidth,
        int32_t bufHeight) const override {
        std::lock_guard<std::mutex> lock(mutex_);
        const int32_t safeBufW = std::max<int32_t>(bufWidth, 1);
        const int32_t safeBufH = std::max<int32_t>(bufHeight, 1);
        int32_t targetW = rectWidth > 0 ? std::clamp(rectWidth, 1, safeBufW) : 0;
        if (targetW <= 0) {
            TypographyPtr probe =
                BuildTypographyLocked(utf8, fontSize, kUnconstrainedLayoutWidth, 0);
            const double rawW = probe
                ? ExtractSingleLineWidth(probe.get())
                : static_cast<double>(BitmapFontRenderer::MeasureWidth(utf8, fontSize));
            targetW = std::clamp(
                std::max<int32_t>(1, static_cast<int32_t>(std::ceil(rawW))), 1, safeBufW);
        }

        TypographyPtr typo = BuildTypographyLocked(
            utf8, fontSize, static_cast<double>(targetW), align);
        if (!typo) {
            return BitmapFontRenderer::RenderTextInRect(
                utf8, fontSize, rectWidth, rectHeight, align, pixelBuf, bufWidth, bufHeight);
        }

        const int32_t rawH = std::max<int32_t>(
            1, static_cast<int32_t>(std::ceil(OH_Drawing_TypographyGetHeight(typo.get()))));
        const int32_t targetH = std::clamp(
            rectHeight > 0 ? std::min(rawH, rectHeight) : rawH, 1, safeBufH);

        if (pixelBuf == nullptr || bufWidth <= 0 || bufHeight <= 0) {
            return targetH;
        }
        PaintTypographyToFontBufLocked(typo.get(), targetW, targetH, 0.0, pixelBuf);
        return targetH;
    }

private:
    TypographyPtr BuildTypographyLocked(
        std::string_view utf8,
        int32_t fontSize,
        double maxLayoutWidth,
        int32_t align) const {
        if (fontCollection_ == nullptr) {
            return nullptr;
        }
        OH_Drawing_TypographyStyle* typoStyle = OH_Drawing_CreateTypographyStyle();
        if (typoStyle == nullptr) {
            return nullptr;
        }
        OH_Drawing_SetTypographyTextDirection(typoStyle, TEXT_DIRECTION_LTR);
        OH_Drawing_SetTypographyTextAlign(typoStyle, MapTextAlign(align));

        OH_Drawing_TextStyle* textStyle = OH_Drawing_CreateTextStyle();
        if (textStyle == nullptr) {
            OH_Drawing_DestroyTypographyStyle(typoStyle);
            return nullptr;
        }
        OH_Drawing_SetTextStyleColor(textStyle, 0xFFFFFFFFu);
        OH_Drawing_SetTextStyleFontSize(textStyle, static_cast<double>(NormalizeSize(fontSize)));
        OH_Drawing_SetTextStyleFontHeight(textStyle, 1.2);
        OH_Drawing_SetTextStyleLocale(textStyle, "zh-Hans");

        OH_Drawing_TypographyCreate* handler =
            OH_Drawing_CreateTypographyHandler(typoStyle, fontCollection_);
        TypographyPtr result;
        if (handler != nullptr) {
            OH_Drawing_TypographyHandlerPushTextStyle(handler, textStyle);
            std::string textCopy(utf8);
            OH_Drawing_TypographyHandlerAddText(handler, textCopy.c_str());
            result.reset(OH_Drawing_CreateTypography(handler));
            if (result) {
                OH_Drawing_TypographyLayout(result.get(), std::max(1.0, maxLayoutWidth));
            }
            OH_Drawing_DestroyTypographyHandler(handler);
        }
        OH_Drawing_DestroyTextStyle(textStyle);
        OH_Drawing_DestroyTypographyStyle(typoStyle);
        return result;
    }

    void PaintTypographyToFontBufLocked(
        OH_Drawing_Typography* typo,
        int32_t targetW,
        int32_t targetH,
        double posY,
        int32_t* pixelBuf) const {
        const size_t byteSize =
            static_cast<size_t>(targetW) * static_cast<size_t>(targetH) * 4u;
        scratchRgba_.assign(byteSize, 0);

        OH_Drawing_Image_Info info{
            targetW, targetH, COLOR_FORMAT_RGBA_8888, ALPHA_FORMAT_PREMUL};
        BitmapPtr bitmap(OH_Drawing_BitmapCreateFromPixels(
            &info, scratchRgba_.data(), static_cast<uint32_t>(targetW * 4)));
        if (bitmap) {
            CanvasPtr canvas(OH_Drawing_CanvasCreate());
            if (canvas) {
                OH_Drawing_CanvasBind(canvas.get(), bitmap.get());
                OH_Drawing_CanvasClear(canvas.get(), 0x00000000u);
                OH_Drawing_TypographyPaint(typo, canvas.get(), 0.0, posY);
            }
        }
        PackRgbaAlphaToFontPixels(
            scratchRgba_.data(),
            targetW,
            targetH,
            targetW * 4,
            pixelBuf,
            targetW,
            targetH);
    }

    OH_Drawing_FontCollection* fontCollection_ = nullptr;
    mutable std::mutex mutex_;
    mutable std::vector<uint8_t> scratchRgba_;
};

} // namespace

std::shared_ptr<IFontRasterizer> CreateOhosFontRasterizer() {
    return std::make_shared<OhosFontRasterizer>();
}

} // namespace inotia4::bridge::jni_bridge
