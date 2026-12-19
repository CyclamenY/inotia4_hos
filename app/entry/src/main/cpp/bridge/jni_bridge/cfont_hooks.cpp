#include "bridge/jni_bridge/cfont_hooks.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace inotia4::bridge::jni_bridge {
namespace {

// 5x7 bitmap font for printable ASCII 0x20..0x7E (5 columns, bits 0..6 top-to-bottom).
constexpr std::array<std::array<uint8_t, 5>, 95> kFont5x7 = {{
    {0x00, 0x00, 0x00, 0x00, 0x00}, // ' '
    {0x00, 0x00, 0x5f, 0x00, 0x00}, // '!'
    {0x00, 0x07, 0x00, 0x07, 0x00}, // '"'
    {0x14, 0x7f, 0x14, 0x7f, 0x14}, // '#'
    {0x24, 0x2a, 0x7f, 0x2a, 0x12}, // '$'
    {0x23, 0x13, 0x08, 0x64, 0x62}, // '%'
    {0x36, 0x49, 0x55, 0x22, 0x50}, // '&'
    {0x00, 0x05, 0x03, 0x00, 0x00}, // '\''
    {0x00, 0x1c, 0x22, 0x41, 0x00}, // '('
    {0x00, 0x41, 0x22, 0x1c, 0x00}, // ')'
    {0x14, 0x08, 0x3e, 0x08, 0x14}, // '*'
    {0x08, 0x08, 0x3e, 0x08, 0x08}, // '+'
    {0x00, 0x50, 0x30, 0x00, 0x00}, // ','
    {0x08, 0x08, 0x08, 0x08, 0x08}, // '-'
    {0x00, 0x60, 0x60, 0x00, 0x00}, // '.'
    {0x20, 0x10, 0x08, 0x04, 0x02}, // '/'
    {0x3e, 0x51, 0x49, 0x45, 0x3e}, // '0'
    {0x00, 0x42, 0x7f, 0x40, 0x00}, // '1'
    {0x42, 0x61, 0x51, 0x49, 0x46}, // '2'
    {0x21, 0x41, 0x45, 0x4b, 0x31}, // '3'
    {0x18, 0x14, 0x12, 0x7f, 0x10}, // '4'
    {0x27, 0x45, 0x45, 0x45, 0x39}, // '5'
    {0x3c, 0x4a, 0x49, 0x49, 0x30}, // '6'
    {0x01, 0x71, 0x09, 0x05, 0x03}, // '7'
    {0x36, 0x49, 0x49, 0x49, 0x36}, // '8'
    {0x06, 0x49, 0x49, 0x29, 0x1e}, // '9'
    {0x00, 0x36, 0x36, 0x00, 0x00}, // ':'
    {0x00, 0x56, 0x36, 0x00, 0x00}, // ';'
    {0x08, 0x14, 0x22, 0x41, 0x00}, // '<'
    {0x14, 0x14, 0x14, 0x14, 0x14}, // '='
    {0x00, 0x41, 0x22, 0x14, 0x08}, // '>'
    {0x02, 0x01, 0x51, 0x09, 0x06}, // '?'
    {0x32, 0x49, 0x79, 0x41, 0x3e}, // '@'
    {0x7e, 0x11, 0x11, 0x11, 0x7e}, // 'A'
    {0x7f, 0x49, 0x49, 0x49, 0x36}, // 'B'
    {0x3e, 0x41, 0x41, 0x41, 0x22}, // 'C'
    {0x7f, 0x41, 0x41, 0x22, 0x1c}, // 'D'
    {0x7f, 0x49, 0x49, 0x49, 0x41}, // 'E'
    {0x7f, 0x09, 0x09, 0x09, 0x01}, // 'F'
    {0x3e, 0x41, 0x49, 0x49, 0x7a}, // 'G'
    {0x7f, 0x08, 0x08, 0x08, 0x7f}, // 'H'
    {0x00, 0x41, 0x7f, 0x41, 0x00}, // 'I'
    {0x20, 0x40, 0x41, 0x3f, 0x01}, // 'J'
    {0x7f, 0x08, 0x14, 0x22, 0x41}, // 'K'
    {0x7f, 0x40, 0x40, 0x40, 0x40}, // 'L'
    {0x7f, 0x02, 0x0c, 0x02, 0x7f}, // 'M'
    {0x7f, 0x04, 0x08, 0x10, 0x7f}, // 'N'
    {0x3e, 0x41, 0x41, 0x41, 0x3e}, // 'O'
    {0x7f, 0x09, 0x09, 0x09, 0x06}, // 'P'
    {0x3e, 0x41, 0x51, 0x21, 0x5e}, // 'Q'
    {0x7f, 0x09, 0x19, 0x29, 0x46}, // 'R'
    {0x46, 0x49, 0x49, 0x49, 0x31}, // 'S'
    {0x01, 0x01, 0x7f, 0x01, 0x01}, // 'T'
    {0x3f, 0x40, 0x40, 0x40, 0x3f}, // 'U'
    {0x1f, 0x20, 0x40, 0x20, 0x1f}, // 'V'
    {0x3f, 0x40, 0x38, 0x40, 0x3f}, // 'W'
    {0x63, 0x14, 0x08, 0x14, 0x63}, // 'X'
    {0x07, 0x08, 0x70, 0x08, 0x07}, // 'Y'
    {0x61, 0x51, 0x49, 0x45, 0x43}, // 'Z'
    {0x00, 0x7f, 0x41, 0x41, 0x00}, // '['
    {0x02, 0x04, 0x08, 0x10, 0x20}, // '\'
    {0x00, 0x41, 0x41, 0x7f, 0x00}, // ']'
    {0x04, 0x02, 0x01, 0x02, 0x04}, // '^'
    {0x40, 0x40, 0x40, 0x40, 0x40}, // '_'
    {0x00, 0x01, 0x02, 0x04, 0x00}, // '`'
    {0x20, 0x54, 0x54, 0x54, 0x78}, // 'a'
    {0x7f, 0x48, 0x44, 0x44, 0x38}, // 'b'
    {0x38, 0x44, 0x44, 0x44, 0x20}, // 'c'
    {0x38, 0x44, 0x44, 0x48, 0x7f}, // 'd'
    {0x38, 0x54, 0x54, 0x54, 0x18}, // 'e'
    {0x08, 0x7e, 0x09, 0x01, 0x02}, // 'f'
    {0x0c, 0x52, 0x52, 0x52, 0x3e}, // 'g'
    {0x7f, 0x08, 0x04, 0x04, 0x78}, // 'h'
    {0x00, 0x44, 0x7d, 0x40, 0x00}, // 'i'
    {0x20, 0x40, 0x44, 0x3d, 0x00}, // 'j'
    {0x7f, 0x10, 0x28, 0x44, 0x00}, // 'k'
    {0x00, 0x41, 0x7f, 0x40, 0x00}, // 'l'
    {0x7c, 0x04, 0x18, 0x04, 0x78}, // 'm'
    {0x7c, 0x08, 0x04, 0x04, 0x78}, // 'n'
    {0x38, 0x44, 0x44, 0x44, 0x38}, // 'o'
    {0x7c, 0x14, 0x14, 0x14, 0x08}, // 'p'
    {0x08, 0x14, 0x14, 0x18, 0x7c}, // 'q'
    {0x7c, 0x08, 0x04, 0x04, 0x08}, // 'r'
    {0x48, 0x54, 0x54, 0x54, 0x20}, // 's'
    {0x04, 0x3f, 0x44, 0x40, 0x20}, // 't'
    {0x3c, 0x40, 0x40, 0x20, 0x7c}, // 'u'
    {0x1c, 0x20, 0x40, 0x20, 0x1c}, // 'v'
    {0x3c, 0x40, 0x30, 0x40, 0x3c}, // 'w'
    {0x44, 0x28, 0x10, 0x28, 0x44}, // 'x'
    {0x0c, 0x50, 0x50, 0x50, 0x3c}, // 'y'
    {0x44, 0x64, 0x54, 0x4c, 0x44}, // 'z'
    {0x00, 0x08, 0x36, 0x41, 0x00}, // '{'
    {0x00, 0x00, 0x7f, 0x00, 0x00}, // '|'
    {0x00, 0x41, 0x36, 0x08, 0x00}, // '}'
    {0x10, 0x08, 0x08, 0x10, 0x08}, // '~'
}};

int32_t NormalizeFontSize(int32_t fontSize) {
    return std::max<int32_t>(fontSize, 8);
}

std::vector<uint32_t> DecodeUtf8Codepoints(std::string_view utf8) {
    std::vector<uint32_t> cps;
    size_t i = 0;
    while (i < utf8.size()) {
        const uint8_t b0 = static_cast<uint8_t>(utf8[i]);
        if (b0 == 0) {
            break;
        }
        uint32_t cp = '?';
        if (b0 < 0x80) {
            cp = b0;
            i += 1;
        } else if ((b0 & 0xE0) == 0xC0 && i + 1 < utf8.size()) {
            cp = ((b0 & 0x1F) << 6) | (static_cast<uint8_t>(utf8[i + 1]) & 0x3F);
            i += 2;
        } else if ((b0 & 0xF0) == 0xE0 && i + 2 < utf8.size()) {
            cp = ((b0 & 0x0F) << 12) |
                 ((static_cast<uint8_t>(utf8[i + 1]) & 0x3F) << 6) |
                 (static_cast<uint8_t>(utf8[i + 2]) & 0x3F);
            i += 3;
        } else if ((b0 & 0xF8) == 0xF0 && i + 3 < utf8.size()) {
            cp = ((b0 & 0x07) << 18) |
                 ((static_cast<uint8_t>(utf8[i + 1]) & 0x3F) << 12) |
                 ((static_cast<uint8_t>(utf8[i + 2]) & 0x3F) << 6) |
                 (static_cast<uint8_t>(utf8[i + 3]) & 0x3F);
            i += 4;
        } else {
            i += 1;
        }
        cps.push_back(cp);
    }
    return cps;
}

int32_t GlyphAdvance(uint32_t cp, int32_t fontSize) {
    const int32_t sz = NormalizeFontSize(fontSize);
    if (cp == '\n' || cp == '\r') {
        return 0;
    }
    if (cp == '\t') {
        return std::max<int32_t>(4, (sz * 6) / 10) * 4;
    }
    if (cp < 0x80) {
        return std::max<int32_t>(4, static_cast<int32_t>(std::lround(sz * 0.6)));
    }
    return sz;
}

struct WrappedLine {
    std::vector<uint32_t> cps;
    int32_t width = 0;
};

std::vector<WrappedLine> WrapCodepoints(
    std::string_view utf8,
    int32_t fontSize,
    int32_t maxWidth) {
    const std::vector<uint32_t> cps = DecodeUtf8Codepoints(utf8);
    std::vector<WrappedLine> lines;
    WrappedLine current;
    for (uint32_t cp : cps) {
        if (cp == '\r') {
            continue;
        }
        if (cp == '\n') {
            lines.push_back(std::move(current));
            current = WrappedLine{};
            continue;
        }
        const int32_t adv = GlyphAdvance(cp, fontSize);
        if (maxWidth > 0 && !current.cps.empty() && current.width + adv > maxWidth) {
            lines.push_back(std::move(current));
            current = WrappedLine{};
        }
        current.cps.push_back(cp);
        current.width += adv;
    }
    if (!current.cps.empty() || lines.empty()) {
        lines.push_back(std::move(current));
    }
    return lines;
}

void DrawCodepoint(
    uint32_t cp,
    int32_t dstX,
    int32_t dstY,
    int32_t fontSize,
    int32_t* pixelBuf,
    int32_t stride,
    int32_t clipW,
    int32_t clipH) {
    if (cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r') {
        return;
    }
    const int32_t sz = NormalizeFontSize(fontSize);
    const int32_t adv = GlyphAdvance(cp, sz);
    const int32_t glyphW = std::max<int32_t>(1, adv - std::max<int32_t>(1, adv / 6));
    const int32_t glyphH = std::max<int32_t>(1, sz);
    const int32_t topPad = std::max<int32_t>(0, (BitmapFontRenderer::LineHeight(sz) - glyphH) / 2);

    auto plot = [&](int32_t px, int32_t py) {
        const int32_t x = dstX + px;
        const int32_t y = dstY + topPad + py;
        if (x >= 0 && x < clipW && y >= 0 && y < clipH) {
            pixelBuf[y * stride + x] = static_cast<int32_t>(0xFFFFFFFFu);
        }
    };

    if (cp >= 0x20 && cp <= 0x7E) {
        const auto& cols = kFont5x7[cp - 0x20];
        for (int32_t py = 0; py < glyphH; ++py) {
            const int32_t sy = (py * 7) / glyphH;
            for (int32_t px = 0; px < glyphW; ++px) {
                const int32_t sx = (px * 5) / glyphW;
                if ((cols[sx] & (1U << sy)) != 0) {
                    plot(px, py);
                }
            }
        }
        return;
    }

    // Fallback outline glyph for non-ASCII UTF-8 codepoints (avoids invisible CJK labels).
    const int32_t stroke = std::max<int32_t>(1, sz / 8);
    for (int32_t py = 0; py < glyphH; ++py) {
        for (int32_t px = 0; px < glyphW; ++px) {
            const bool border =
                px < stroke || px >= glyphW - stroke ||
                py < stroke || py >= glyphH - stroke;
            if (border) {
                plot(px, py);
            }
        }
    }
}

std::string ReadByteArrayAsString(JniRuntime& rt, jobject byteArrObj) {
    if (byteArrObj == nullptr) {
        return {};
    }
    auto* env = rt.Env();
    auto* arr = reinterpret_cast<jbyteArray>(byteArrObj);
    const jsize len = env->functions->GetArrayLength(env, arr);
    if (len <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(len), '\0');
    env->functions->GetByteArrayRegion(
        env, arr, 0, len, reinterpret_cast<jbyte*>(out.data()));
    // Strip trailing NUL if native caller included one.
    while (!out.empty() && out.back() == '\0') {
        out.pop_back();
    }
    return out;
}

void ClearPixelBuffer(
    int32_t* pixelBuf,
    int32_t targetW,
    int32_t targetH,
    int32_t bufWidth,
    int32_t bufHeight) {
    const size_t totalPixels = static_cast<size_t>(targetW) * static_cast<size_t>(targetH);
    const size_t maxPixels = static_cast<size_t>(bufWidth) * static_cast<size_t>(bufHeight);
    std::memset(pixelBuf, 0, std::min(totalPixels, maxPixels) * sizeof(int32_t));
}

class ScopedIntArrayElements {
public:
    ScopedIntArrayElements(JNIEnv* env, jobject arrObj)
        : env_(env), arr_(reinterpret_cast<jintArray>(arrObj)) {
        if (env_ != nullptr && arr_ != nullptr) {
            ptr_ = env_->functions->GetIntArrayElements(env_, arr_, nullptr);
        }
    }

    ~ScopedIntArrayElements() {
        if (env_ != nullptr && arr_ != nullptr && ptr_ != nullptr) {
            env_->functions->ReleaseIntArrayElements(env_, arr_, ptr_, 0);
        }
    }

    ScopedIntArrayElements(const ScopedIntArrayElements&) = delete;
    ScopedIntArrayElements& operator=(const ScopedIntArrayElements&) = delete;

    jint* Get() const { return ptr_; }

private:
    JNIEnv* env_ = nullptr;
    jintArray arr_ = nullptr;
    jint* ptr_ = nullptr;
};

class BitmapFontRasterizer final : public IFontRasterizer {
public:
    int32_t LineHeight(int32_t fontSize) const override {
        return BitmapFontRenderer::LineHeight(fontSize);
    }
    int32_t MeasureWidth(std::string_view utf8, int32_t fontSize) const override {
        return BitmapFontRenderer::MeasureWidth(utf8, fontSize);
    }
    void MeasureInRect(
        std::string_view utf8,
        int32_t fontSize,
        int32_t rectWidth,
        int32_t rectHeight,
        int32_t* outWidth,
        int32_t* outHeight) const override {
        BitmapFontRenderer::MeasureInRect(
            utf8, fontSize, rectWidth, rectHeight, outWidth, outHeight);
    }
    int32_t RenderText(
        std::string_view utf8,
        int32_t fontSize,
        int32_t* pixelBuf,
        int32_t bufWidth,
        int32_t bufHeight,
        int32_t* outHeight) const override {
        return BitmapFontRenderer::RenderText(
            utf8, fontSize, pixelBuf, bufWidth, bufHeight, outHeight);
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
        return BitmapFontRenderer::RenderTextInRect(
            utf8, fontSize, rectWidth, rectHeight, align, pixelBuf, bufWidth, bufHeight);
    }
};

} // namespace

std::shared_ptr<IFontRasterizer> CreateBitmapFontRasterizer() {
    return std::make_shared<BitmapFontRasterizer>();
}

void PackRgbaAlphaToFontPixels(
    const uint8_t* srcRgba,
    int32_t srcWidth,
    int32_t srcHeight,
    int32_t srcRowBytes,
    int32_t* dstPixels,
    int32_t dstWidth,
    int32_t dstHeight) {
    if (dstPixels == nullptr || dstWidth <= 0 || dstHeight <= 0) {
        return;
    }
    std::memset(
        dstPixels,
        0,
        static_cast<size_t>(dstWidth) * static_cast<size_t>(dstHeight) * sizeof(int32_t));
    if (srcRgba == nullptr || srcWidth <= 0 || srcHeight <= 0 || srcRowBytes < srcWidth * 4) {
        return;
    }
    const int32_t copyW = std::min(srcWidth, dstWidth);
    const int32_t copyH = std::min(srcHeight, dstHeight);
    for (int32_t y = 0; y < copyH; ++y) {
        const uint8_t* srcRow = srcRgba + static_cast<size_t>(y) * static_cast<size_t>(srcRowBytes);
        int32_t* dstRow = dstPixels + static_cast<size_t>(y) * static_cast<size_t>(dstWidth);
        for (int32_t x = 0; x < copyW; ++x) {
            const uint8_t alpha = srcRow[static_cast<size_t>(x) * 4u + 3u];
            dstRow[x] = (alpha == 0)
                ? 0
                : static_cast<int32_t>((static_cast<uint32_t>(alpha) << 24) | 0x00FFFFFFu);
        }
    }
}

int32_t BitmapFontRenderer::LineHeight(int32_t fontSize) {
    const int32_t sz = NormalizeFontSize(fontSize);
    return std::max<int32_t>(1, static_cast<int32_t>(static_cast<float>(sz) * 1.3f));
}

int32_t BitmapFontRenderer::MeasureWidth(std::string_view utf8, int32_t fontSize) {
    const std::vector<uint32_t> cps = DecodeUtf8Codepoints(utf8);
    int32_t width = 0;
    for (uint32_t cp : cps) {
        width += GlyphAdvance(cp, fontSize);
    }
    return std::max<int32_t>(width, 1);
}

void BitmapFontRenderer::MeasureInRect(
    std::string_view utf8,
    int32_t fontSize,
    int32_t rectWidth,
    int32_t rectHeight,
    int32_t* outWidth,
    int32_t* outHeight) {
    const auto lines = WrapCodepoints(utf8, fontSize, rectWidth);
    int32_t maxW = 1;
    for (const auto& line : lines) {
        maxW = std::max(maxW, line.width);
    }
    if (rectWidth > 0) {
        maxW = std::min(maxW, rectWidth);
    }
    int32_t totalH = static_cast<int32_t>(lines.size()) * LineHeight(fontSize);
    if (rectHeight > 0) {
        totalH = std::min(totalH, rectHeight);
    }
    if (outWidth != nullptr) {
        *outWidth = maxW;
    }
    if (outHeight != nullptr) {
        *outHeight = std::max<int32_t>(totalH, 1);
    }
}

int32_t BitmapFontRenderer::RenderText(
    std::string_view utf8,
    int32_t fontSize,
    int32_t* pixelBuf,
    int32_t bufWidth,
    int32_t bufHeight,
    int32_t* outHeight) {
    const int32_t lineH = std::clamp(LineHeight(fontSize), 1, std::max<int32_t>(bufHeight, 1));
    const int32_t measuredW = MeasureWidth(utf8, fontSize);
    const int32_t drawnW = std::clamp(measuredW, 1, std::max<int32_t>(bufWidth, 1));
    if (outHeight != nullptr) {
        *outHeight = lineH;
    }
    if (pixelBuf == nullptr || bufWidth <= 0 || bufHeight <= 0) {
        return drawnW;
    }

    ClearPixelBuffer(pixelBuf, drawnW, lineH, bufWidth, bufHeight);

    const std::vector<uint32_t> cps = DecodeUtf8Codepoints(utf8);
    int32_t penX = 0;
    for (uint32_t cp : cps) {
        const int32_t adv = GlyphAdvance(cp, fontSize);
        if (penX >= drawnW) {
            break;
        }
        DrawCodepoint(cp, penX, 0, fontSize, pixelBuf, drawnW, drawnW, lineH);
        penX += adv;
    }
    return drawnW;
}

int32_t BitmapFontRenderer::RenderTextInRect(
    std::string_view utf8,
    int32_t fontSize,
    int32_t rectWidth,
    int32_t rectHeight,
    int32_t align,
    int32_t* pixelBuf,
    int32_t bufWidth,
    int32_t bufHeight) {
    const int32_t targetW = std::clamp(rectWidth > 0 ? rectWidth : MeasureWidth(utf8, fontSize),
                                       1, std::max<int32_t>(bufWidth, 1));
    const int32_t lineH = LineHeight(fontSize);
    const auto lines = WrapCodepoints(utf8, fontSize, targetW);
    const int32_t rawH = static_cast<int32_t>(lines.size()) * lineH;
    const int32_t targetH = std::clamp(
        rectHeight > 0 ? std::min(rawH, rectHeight) : rawH,
        1,
        std::max<int32_t>(bufHeight, 1));

    if (pixelBuf == nullptr || bufWidth <= 0 || bufHeight <= 0) {
        return targetH;
    }

    ClearPixelBuffer(pixelBuf, targetW, targetH, bufWidth, bufHeight);

    int32_t penY = 0;
    for (const auto& line : lines) {
        if (penY >= targetH) {
            break;
        }
        int32_t penX = 0;
        if (align == 1) {
            penX = std::max<int32_t>(0, targetW - line.width);
        } else if (align == 2) {
            penX = std::max<int32_t>(0, (targetW - line.width) / 2);
        }
        for (uint32_t cp : line.cps) {
            if (penX >= targetW) {
                break;
            }
            DrawCodepoint(cp, penX, penY, fontSize, pixelBuf, targetW, targetW, targetH);
            penX += GlyphAdvance(cp, fontSize);
        }
        penY += lineH;
    }
    return targetH;
}

void RegisterCFontHooks(
    JniRuntime& runtime,
    jobject fontBufGlobal,
    int32_t bufWidth,
    int32_t bufHeight,
    std::shared_ptr<IFontRasterizer> rasterizer) {
    if (!rasterizer) {
        rasterizer = CreateBitmapFontRasterizer();
    }
    for (const char* className : {"com/com2us/wrapper/font/CFont", "com/com2us/wrapper/font/CSGLFont"}) {
        runtime.RegisterMethodHandler(
            className,
            "getStringWidth",
            "([BII)I",
            false,
            [rasterizer](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
                jvalue out{};
                if (args.size() < 2) {
                    return out;
                }
                const std::string text = ReadByteArrayAsString(rt, args[0].l);
                out.i = rasterizer->MeasureWidth(text, args[1].i);
                return out;
            });

        runtime.RegisterMethodHandler(
            className,
            "drawText",
            "([BII)I",
            false,
            [fontBufGlobal, bufWidth, bufHeight, rasterizer](
                JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
                jvalue out{};
                if (args.size() < 2) {
                    return out;
                }
                const std::string text = ReadByteArrayAsString(rt, args[0].l);
                ScopedIntArrayElements pixels(rt.Env(), fontBufGlobal);
                out.i = rasterizer->RenderText(
                    text, args[1].i, pixels.Get(), bufWidth, bufHeight);
                return out;
            });

        runtime.RegisterMethodHandler(
            className,
            "drawText",
            "([BII[I)I",
            false,
            [fontBufGlobal, bufWidth, bufHeight, rasterizer](
                JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
                jvalue out{};
                if (args.size() < 2) {
                    return out;
                }
                const std::string text = ReadByteArrayAsString(rt, args[0].l);
                ScopedIntArrayElements pixels(rt.Env(), fontBufGlobal);
                out.i = rasterizer->RenderText(
                    text, args[1].i, pixels.Get(), bufWidth, bufHeight);
                if (args.size() >= 4 && args[3].l != nullptr) {
                    auto* env = rt.Env();
                    auto* outArr = reinterpret_cast<jintArray>(args[3].l);
                    if (env->functions->GetArrayLength(env, outArr) >= 1) {
                        // -1 signals to __utilDrawString that the entire string was drawn.
                        const jint doneMarker = -1;
                        env->functions->SetIntArrayRegion(env, outArr, 0, 1, &doneMarker);
                    }
                }
                return out;
            });

        // jGetStringWidthHeightInRect passes:
        //   args[0]=bytes, args[1]=fontSize, args[2]=encoding,
        //   args[3]=rectWidth, args[4]=lineBreakMode, args[5]=outSize[2].
        runtime.RegisterMethodHandler(
            className,
            "getStringWidthHeightInRect",
            "([BIIII[I)I",
            false,
            [rasterizer](JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
                jvalue out{};
                if (args.size() < 5) {
                    return out;
                }
                const std::string text = ReadByteArrayAsString(rt, args[0].l);
                int32_t w = 1;
                int32_t h = 1;
                rasterizer->MeasureInRect(text, args[1].i, args[3].i, 0, &w, &h);
                if (args.size() >= 6 && args[5].l != nullptr) {
                    auto* env = rt.Env();
                    auto* outArr = reinterpret_cast<jintArray>(args[5].l);
                    if (env->functions->GetArrayLength(env, outArr) >= 2) {
                        const jint dims[2] = {w, h};
                        env->functions->SetIntArrayRegion(env, outArr, 0, 2, dims);
                    }
                }
                out.i = w;
                return out;
            });

        // jDrawTextInRect passes:
        //   args[0]=bytes, args[1]=fontSize, args[2]=encoding,
        //   args[3]=align (0=left, 1=right, 2=center), args[4]=rectWidth, args[5]=lineBreakMode.
        runtime.RegisterMethodHandler(
            className,
            "drawTextInRect",
            "([BIIIII)I",
            false,
            [fontBufGlobal, bufWidth, bufHeight, rasterizer](
                JniRuntime& rt, jobject, const std::vector<jvalue>& args) {
                jvalue out{};
                if (args.size() < 6) {
                    return out;
                }
                const std::string text = ReadByteArrayAsString(rt, args[0].l);
                ScopedIntArrayElements pixels(rt.Env(), fontBufGlobal);
                out.i = rasterizer->RenderTextInRect(
                    text, args[1].i, args[4].i, 0, args[3].i, pixels.Get(), bufWidth, bufHeight);
                return out;
            });
    }
}

} // namespace inotia4::bridge::jni_bridge
