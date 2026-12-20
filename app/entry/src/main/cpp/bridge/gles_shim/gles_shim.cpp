#include "bridge/gles_shim/gles_shim.h"

#include <GLES3/gl3.h>
#include <hilog/log.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <mutex>
#include <string_view>
#include <vector>

#include "bridge/gles_shim/gles_enums.h"
#include "bridge/gles_shim/gles_post_process.h"
#include "bridge/gles_shim/gles_state_machine.h"
#include "bridge/gles_shim/gles_symbol_table.h"
#include "bridge/gles_shim/gles_texture_preprocess.h"
#include "core/fixed_point.h"

#undef LOG_DOMAIN
#undef LOG_TAG
#define LOG_DOMAIN 0x0000
#define LOG_TAG "Inotia4GlesShim"

namespace inotia4::bridge::gles_shim {
namespace {

using GLclampx = GLfixed;

// GLES 1.1 -> 2.0 generic shader:
// Emulates fixed-function MVP transform, point sprite size, constant-vs-array color,
// two texture units (GL_TEXTURE0 + GL_TEXTURE1) with per-unit texture matrix,
// 4 glTexEnv modes (MODULATE/REPLACE/ADD/DECAL), and glAlphaFunc discard.
constexpr char kVertexShaderSrc[] = R"(
#version 100
attribute vec4 aPosition;
attribute vec4 aColor;
attribute vec2 aTexCoord;
attribute vec2 aTexCoord1;
uniform mat4 uMVP;
uniform mat4 uTexMatrix;
uniform mat4 uTexMatrix1;
uniform float uPointSize;
uniform int uUseColorArray;
uniform vec4 uCurrentColor;
varying vec4 vColor;
varying vec2 vTexCoord;
varying vec2 vTexCoord1;
void main() {
    gl_Position = uMVP * aPosition;
    gl_PointSize = uPointSize;
    vColor = (uUseColorArray != 0) ? aColor : uCurrentColor;
    vTexCoord = (uTexMatrix * vec4(aTexCoord, 0.0, 1.0)).xy;
    vTexCoord1 = (uTexMatrix1 * vec4(aTexCoord1, 0.0, 1.0)).xy;
}
)";

constexpr char kFragmentShaderSrc[] = R"(
#version 100
// OpenGL ES 2.0 fragment shaders default to mediump (often FP16), which loses
// sub-texel precision on 1024x1024+ atlases; request highp when supported.
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif
uniform int uUseTexture;
uniform int uTexIsAlpha;
uniform sampler2D uTexture;
uniform int uTexEnvMode;
uniform int uSharpBilinearEnabled;
uniform vec2 uTexSize;
uniform vec2 uTexScale;
uniform int uUseTexture1;
uniform int uTex1IsAlpha;
uniform sampler2D uTexture1;
uniform int uTexEnvMode1;
uniform vec2 uTex1Size;
uniform vec2 uTex1Scale;
uniform int uAlphaTestEnabled;
uniform int uAlphaFunc;
uniform float uAlphaRef;
varying vec4 vColor;
varying vec2 vTexCoord;
varying vec2 vTexCoord1;

vec2 computeSharpBilinearUv(vec2 uv, vec2 texSize, vec2 scale) {
    if (texSize.x <= 0.0 || texSize.y <= 0.0) {
        return uv;
    }
    if (scale.x <= 1.0 && scale.y <= 1.0) {
        return uv;
    }
    // Sharp-Bilinear: snap interior texel coordinates to the texel center (k + 0.5)
    // and reserve a 1-screen-pixel (1/scale texel) linear blend band at each border.
    // Axes with scale <= 1.0 clamp to 1.0 (regionRange = 0), reducing to raw GL_LINEAR.
    vec2 effScale = max(scale, vec2(1.0));
    vec2 texel = uv * texSize;
    vec2 texelFloored = floor(texel);
    vec2 s = fract(texel);
    vec2 regionRange = 0.5 - 0.5 / effScale;
    vec2 centerDist = s - 0.5;
    vec2 f = clamp(
        (centerDist - clamp(centerDist, -regionRange, regionRange)) * effScale + 0.5,
        0.0,
        1.0);
    return (texelFloored + f) / texSize;
}

vec2 resolveSampleUv(vec2 uv, int isAlpha, vec2 texSize, vec2 scale) {
    // Keep GL_ALPHA (OH_Drawing vector font) textures on raw GL_LINEAR sampling.
    if (uSharpBilinearEnabled == 0 || isAlpha != 0) {
        return uv;
    }
    return computeSharpBilinearUv(uv, texSize, scale);
}

vec4 applyTexEnv(vec4 prev, vec4 tex, int isAlpha, int mode) {
    if (isAlpha != 0) {
        // OpenGL ES 1.1 Table 3.18: GL_ALPHA textures preserve prev.rgb across texEnv modes.
        return vec4(prev.rgb, (mode == 1) ? tex.a : (prev.a * tex.a));
    }
    if (mode == 1) {
        return tex;
    }
    if (mode == 2) {
        return vec4(clamp(prev.rgb + tex.rgb, 0.0, 1.0), prev.a * tex.a);
    }
    if (mode == 3) {
        return vec4(mix(prev.rgb, tex.rgb, tex.a), prev.a);
    }
    return prev * tex;
}

void main() {
    vec4 color = vColor;
    if (uUseTexture != 0) {
        vec2 uv0 = resolveSampleUv(vTexCoord, uTexIsAlpha, uTexSize, uTexScale);
        color = applyTexEnv(color, texture2D(uTexture, uv0), uTexIsAlpha, uTexEnvMode);
    }
    if (uUseTexture1 != 0) {
        vec2 uv1 = resolveSampleUv(vTexCoord1, uTex1IsAlpha, uTex1Size, uTex1Scale);
        color = applyTexEnv(color, texture2D(uTexture1, uv1), uTex1IsAlpha, uTexEnvMode1);
    }
    if (uAlphaTestEnabled != 0) {
        bool pass = true;
        if (uAlphaFunc == 0) pass = false;
        else if (uAlphaFunc == 1) pass = (color.a < uAlphaRef);
        else if (uAlphaFunc == 2) pass = (color.a == uAlphaRef);
        else if (uAlphaFunc == 3) pass = (color.a <= uAlphaRef);
        else if (uAlphaFunc == 4) pass = (color.a > uAlphaRef);
        else if (uAlphaFunc == 5) pass = (color.a != uAlphaRef);
        else if (uAlphaFunc == 6) pass = (color.a >= uAlphaRef);
        if (!pass) {
            discard;
        }
    }
    gl_FragColor = color;
}
)";

// GLES 3.0 (#version 300 es) main shader: uses textureSize() directly on the GPU
// while keeping GL_ALPHA (OH_Drawing font) textures on raw GL_LINEAR sampling.
constexpr char kVertexShaderEs3Src[] = R"(#version 300 es
in vec4 aPosition;
in vec4 aColor;
in vec2 aTexCoord;
in vec2 aTexCoord1;
uniform mat4 uMVP;
uniform mat4 uTexMatrix;
uniform mat4 uTexMatrix1;
uniform float uPointSize;
uniform int uUseColorArray;
uniform vec4 uCurrentColor;
out mediump vec4 vColor;
out highp vec2 vTexCoord;
out highp vec2 vTexCoord1;
void main() {
    gl_Position = uMVP * aPosition;
    gl_PointSize = uPointSize;
    vColor = (uUseColorArray != 0) ? aColor : uCurrentColor;
    vTexCoord = (uTexMatrix * vec4(aTexCoord, 0.0, 1.0)).xy;
    vTexCoord1 = (uTexMatrix1 * vec4(aTexCoord1, 0.0, 1.0)).xy;
}
)";

constexpr char kFragmentShaderEs3Src[] = R"(#version 300 es
precision highp float;
precision highp int;
uniform int uUseTexture;
uniform int uTexIsAlpha;
uniform sampler2D uTexture;
uniform int uTexEnvMode;
uniform int uSharpBilinearEnabled;
uniform vec2 uTexSize;
uniform vec2 uTexScale;
uniform int uTexFilterKind;
uniform ivec2 uTexMaxTexel;
uniform int uUseTexture1;
uniform int uTex1IsAlpha;
uniform sampler2D uTexture1;
uniform int uTexEnvMode1;
uniform vec2 uTex1Size;
uniform vec2 uTex1Scale;
uniform int uTex1FilterKind;
uniform ivec2 uTex1MaxTexel;
uniform float uStaticAtlasSharpness;
uniform int uAlphaTestEnabled;
uniform int uAlphaFunc;
uniform float uAlphaRef;
in mediump vec4 vColor;
in highp vec2 vTexCoord;
in highp vec2 vTexCoord1;
out mediump vec4 fragColor;

vec2 computeSharpBilinearUv(vec2 uv, vec2 texSize, vec2 scale) {
    if (texSize.x <= 0.0 || texSize.y <= 0.0) {
        return uv;
    }
    if (scale.x <= 1.0 && scale.y <= 1.0) {
        return uv;
    }
    vec2 effScale = max(scale, vec2(1.0));
    vec2 texel = uv * texSize;
    vec2 texelFloored = floor(texel);
    vec2 s = fract(texel);
    vec2 regionRange = 0.5 - 0.5 / effScale;
    vec2 centerDist = s - 0.5;
    vec2 f = clamp(
        (centerDist - clamp(centerDist, -regionRange, regionRange)) * effScale + 0.5,
        0.0,
        1.0);
    return (texelFloored + f) / texSize;
}

vec2 resolveSampleUv(sampler2D texSampler, vec2 uv, int isAlpha, vec2 fallbackSize, vec2 scale) {
    // Keep GL_ALPHA (OH_Drawing vector font) textures on raw GL_LINEAR sampling.
    if (uSharpBilinearEnabled == 0 || isAlpha != 0) {
        return uv;
    }
    vec2 hwSize = vec2(textureSize(texSampler, 0));
    vec2 activeSize = (hwSize.x > 0.0 && hwSize.y > 0.0) ? hwSize : fallbackSize;
    return computeSharpBilinearUv(uv, activeSize, scale);
}

vec4 catmullRomWeights(float t) {
    float t2 = t * t;
    float t3 = t2 * t;
    return vec4(
        -0.5 * t + t2 - 0.5 * t3,
         1.0 - 2.5 * t2 + 1.5 * t3,
         0.5 * t + 2.0 * t2 - 1.5 * t3,
        -0.5 * t2 + 0.5 * t3);
}

float atlasLuma(vec3 c) {
    return dot(c, vec3(0.299, 0.587, 0.114));
}

// Alpha-safe anti-ringing 4x4 Catmull-Rom + mild 5-tap CAS sharpening for static
// GL_RGBA atlases (portraits, title illustrations, UI panels/icons).
// Accumulates premultiplied RGB weighted by alpha so transparent (a==0) pixels
// never cause dark halos, clamps both RGB and alpha to local 2x2 visible bounds
// so negative bicubic lobes cannot leak alpha into transparent gutters, and
// clamps texelFetch to content bounds to avoid uninitialized POT padding.
void accumulateVisibleBounds(
    vec4 s,
    inout vec3 minRgb,
    inout vec3 maxRgb,
    inout float minL,
    inout float maxL,
    inout bool anyVisible) {
    if (s.a <= 0.0) {
        return;
    }
    float l = atlasLuma(s.rgb);
    if (!anyVisible) {
        minRgb = s.rgb;
        maxRgb = s.rgb;
        minL = l;
        maxL = l;
        anyVisible = true;
    } else {
        minRgb = min(minRgb, s.rgb);
        maxRgb = max(maxRgb, s.rgb);
        minL = min(minL, l);
        maxL = max(maxL, l);
    }
}

vec4 fetchClampedTexel(sampler2D texSampler, ivec2 p, ivec2 maxTexel) {
    return texelFetch(texSampler, clamp(p, ivec2(0), maxTexel), 0);
}

vec4 sampleStaticAtlasAdaptive(
    sampler2D texSampler,
    vec2 uv,
    ivec2 maxTexelHint) {
    ivec2 hwSizeI = textureSize(texSampler, 0);
    if (hwSizeI.x <= 0 || hwSizeI.y <= 0) {
        return texture(texSampler, uv);
    }
    ivec2 hwMax = max(hwSizeI - 1, ivec2(0));
    ivec2 maxTexel = (maxTexelHint.x >= 0 && maxTexelHint.y >= 0)
        ? min(maxTexelHint, hwMax)
        : hwMax;
    vec2 texSize = vec2(hwSizeI);

    vec2 pp = uv * texSize - 0.5;
    vec2 fp = floor(pp);
    ivec2 p0 = ivec2(fp);
    vec2 f = pp - fp;

    // Evaluate 4 center bilinear taps first for alpha-safe bounds and fallback.
    vec4 cf = fetchClampedTexel(texSampler, p0 + ivec2(0, 0), maxTexel);
    vec4 cg = fetchClampedTexel(texSampler, p0 + ivec2(1, 0), maxTexel);
    vec4 cj = fetchClampedTexel(texSampler, p0 + ivec2(0, 1), maxTexel);
    vec4 ck = fetchClampedTexel(texSampler, p0 + ivec2(1, 1), maxTexel);

    vec3 min4Rgb = vec3(1.0);
    vec3 max4Rgb = vec3(0.0);
    float minL = 1.0;
    float maxL = 0.0;
    bool anyVisible = false;
    accumulateVisibleBounds(cf, min4Rgb, max4Rgb, minL, maxL, anyVisible);
    accumulateVisibleBounds(cg, min4Rgb, max4Rgb, minL, maxL, anyVisible);
    accumulateVisibleBounds(cj, min4Rgb, max4Rgb, minL, maxL, anyVisible);
    accumulateVisibleBounds(ck, min4Rgb, max4Rgb, minL, maxL, anyVisible);

    // Prevent signed Catmull-Rom negative lobes from leaking non-zero alpha into
    // fully transparent gutters.
    if (!anyVisible) {
        return vec4(cf.rgb, 0.0);
    }

    float min4A = min(min(cf.a, cg.a), min(cj.a, ck.a));
    float max4A = max(max(cf.a, cg.a), max(cj.a, ck.a));

    float bW00 = (1.0 - f.x) * (1.0 - f.y);
    float bW10 = f.x * (1.0 - f.y);
    float bW01 = (1.0 - f.x) * f.y;
    float bW11 = f.x * f.y;
    float bAlpha = cf.a * bW00 + cg.a * bW10 + cj.a * bW01 + ck.a * bW11;
    vec3 bPremul = cf.rgb * (cf.a * bW00) + cg.rgb * (cg.a * bW10) +
                   cj.rgb * (cj.a * bW01) + ck.rgb * (ck.a * bW11);
    vec3 bilinRgb = (bAlpha > 1e-4) ? (bPremul / bAlpha) : min4Rgb;

    vec4 wx = catmullRomWeights(f.x);
    vec4 wy = catmullRomWeights(f.y);
    vec3 premulSum = vec3(0.0);
    float alphaSum = 0.0;
    // Cache 4x4 grid so the 5-tap CAS cross reuses already-fetched texels.
    vec4 grid[16];
    for (int j = 0; j < 4; ++j) {
        float rowW = wy[j];
        int ty = clamp(p0.y + j - 1, 0, maxTexel.y);
        for (int i = 0; i < 4; ++i) {
            int tx = clamp(p0.x + i - 1, 0, maxTexel.x);
            vec4 s = texelFetch(texSampler, ivec2(tx, ty), 0);
            grid[j * 4 + i] = s;
            float wa = wx[i] * rowW * s.a;
            premulSum += s.rgb * wa;
            alphaSum += wa;
        }
    }

    float outA = clamp(alphaSum, min4A, max4A);
    vec3 bicubicRgb = (alphaSum > max(0.25 * bAlpha, 1e-4))
        ? clamp(premulSum / alphaSum, min4Rgb, max4Rgb)
        : bilinRgb;

    // True 5-tap CAS cross around the nearest center texel in the 4x4 grid
    // (indices (1..2, 1..2) always have all 4 cardinal neighbors inside 0..3).
    int ci = (f.x >= 0.5) ? 2 : 1;
    int cjIdx = (f.y >= 0.5) ? 2 : 1;
    vec4 cm = grid[cjIdx * 4 + ci];
    if (cm.a > 0.0) {
        vec4 cn = grid[(cjIdx - 1) * 4 + ci];
        vec4 cs = grid[(cjIdx + 1) * 4 + ci];
        vec4 cw = grid[cjIdx * 4 + (ci - 1)];
        vec4 ce = grid[cjIdx * 4 + (ci + 1)];
        vec3 nRgb = (cn.a > 0.0) ? cn.rgb : cm.rgb;
        vec3 sRgb = (cs.a > 0.0) ? cs.rgb : cm.rgb;
        vec3 wRgb = (cw.a > 0.0) ? cw.rgb : cm.rgb;
        vec3 eRgb = (ce.a > 0.0) ? ce.rgb : cm.rgb;
        float mL = atlasLuma(cm.rgb);
        float nL = atlasLuma(nRgb);
        float sL = atlasLuma(sRgb);
        float wL = atlasLuma(wRgb);
        float eL = atlasLuma(eRgb);
        float mn5 = min(mL, min(min(nL, sL), min(wL, eL)));
        float mx5 = max(mL, max(max(nL, sL), max(wL, eL)));
        float amp = clamp(min(mn5, 1.0 - mx5) / max(mx5, 1e-4), 0.0, 1.0);
        // Runtime-tunable CAS sharpening lobe clamped to [min4Rgb, max4Rgb].
        // At uStaticAtlasSharpness == 0.0, only anti-ringing Catmull-Rom applies.
        float sharp = clamp(uStaticAtlasSharpness, 0.0, 1.0);
        if (sharp > 0.0) {
            float peak = -1.0 / mix(8.0, 5.0, sharp);
            float wCas = sqrt(amp) * peak;
            vec3 casDelta = ((wCas * (nRgb + sRgb + wRgb + eRgb) + cm.rgb) / (4.0 * wCas + 1.0)) - cm.rgb;
            bicubicRgb = clamp(bicubicRgb + casDelta, min4Rgb, max4Rgb);
        }
    }
    return vec4(bicubicRgb, outA);
}

// Values match TextureSamplePath enum: 0=kLinear, 1=kSharpBilinear, 2=kStaticAtlasAdaptive.
vec4 sampleUnitTexture(
    sampler2D texSampler,
    vec2 uv,
    int isAlpha,
    int filterKind,
    vec2 fallbackSize,
    vec2 scale,
    ivec2 maxTexelHint) {
    // Keep GL_ALPHA (OH_Drawing vector font) textures strictly on raw GL_LINEAR.
    if (isAlpha != 0 || filterKind == 0) {
        return texture(texSampler, uv);
    }
    if (filterKind == 2) {
        return sampleStaticAtlasAdaptive(texSampler, uv, maxTexelHint);
    }
    vec2 uvResolved = resolveSampleUv(texSampler, uv, isAlpha, fallbackSize, scale);
    return texture(texSampler, uvResolved);
}

vec4 applyTexEnv(vec4 prev, vec4 tex, int isAlpha, int mode) {
    if (isAlpha != 0) {
        // OpenGL ES 1.1 Table 3.18: GL_ALPHA textures preserve prev.rgb across texEnv modes.
        return vec4(prev.rgb, (mode == 1) ? tex.a : (prev.a * tex.a));
    }
    if (mode == 1) {
        return tex;
    }
    if (mode == 2) {
        return vec4(clamp(prev.rgb + tex.rgb, 0.0, 1.0), prev.a * tex.a);
    }
    if (mode == 3) {
        return vec4(mix(prev.rgb, tex.rgb, tex.a), prev.a);
    }
    return prev * tex;
}

void main() {
    vec4 color = vColor;
    if (uUseTexture != 0) {
        vec4 t0 = sampleUnitTexture(
            uTexture, vTexCoord, uTexIsAlpha, uTexFilterKind, uTexSize, uTexScale, uTexMaxTexel);
        color = applyTexEnv(color, t0, uTexIsAlpha, uTexEnvMode);
    }
    if (uUseTexture1 != 0) {
        vec4 t1 = sampleUnitTexture(
            uTexture1, vTexCoord1, uTex1IsAlpha, uTex1FilterKind, uTex1Size, uTex1Scale, uTex1MaxTexel);
        color = applyTexEnv(color, t1, uTex1IsAlpha, uTexEnvMode1);
    }
    if (uAlphaTestEnabled != 0) {
        bool pass = true;
        if (uAlphaFunc == 0) pass = false;
        else if (uAlphaFunc == 1) pass = (color.a < uAlphaRef);
        else if (uAlphaFunc == 2) pass = (color.a == uAlphaRef);
        else if (uAlphaFunc == 3) pass = (color.a <= uAlphaRef);
        else if (uAlphaFunc == 4) pass = (color.a > uAlphaRef);
        else if (uAlphaFunc == 5) pass = (color.a != uAlphaRef);
        else if (uAlphaFunc == 6) pass = (color.a >= uAlphaRef);
        if (!pass) {
            discard;
        }
    }
    fragColor = color;
}
)";

struct ShaderCache {
    GLuint program = 0;
    GLint aPosition = -1;
    GLint aColor = -1;
    GLint aTexCoord = -1;
    GLint aTexCoord1 = -1;
    GLint uMVP = -1;
    GLint uTexMatrix = -1;
    GLint uTexMatrix1 = -1;
    GLint uPointSize = -1;
    GLint uUseColorArray = -1;
    GLint uCurrentColor = -1;
    GLint uUseTexture = -1;
    GLint uTexIsAlpha = -1;
    GLint uTexture = -1;
    GLint uTexEnvMode = -1;
    GLint uSharpBilinearEnabled = -1;
    GLint uTexSize = -1;
    GLint uTexScale = -1;
    GLint uTexFilterKind = -1;
    GLint uTexMaxTexel = -1;
    GLint uUseTexture1 = -1;
    GLint uTex1IsAlpha = -1;
    GLint uTexture1 = -1;
    GLint uTexEnvMode1 = -1;
    GLint uTex1Size = -1;
    GLint uTex1Scale = -1;
    GLint uTex1FilterKind = -1;
    GLint uTex1MaxTexel = -1;
    GLint uStaticAtlasSharpness = -1;
    GLint uAlphaTestEnabled = -1;
    GLint uAlphaFunc = -1;
    GLint uAlphaRef = -1;
    GLuint testTexture = 0;
};

std::mutex g_shimMutex;
GlesStateMachine g_state;
ShaderCache g_shader;
GlesPostProcessor g_postProcessor;
std::atomic<bool> g_frameDirty{false};
std::atomic<int32_t> g_glesMajorVersion{0};
std::atomic<int32_t> g_maxTextureSize{0};
std::atomic<bool> g_postProcessReady{false};
std::atomic<int32_t> g_filterMode{static_cast<int32_t>(TextureFilterMode::kFsr)};
std::atomic<float> g_staticAtlasSharpness{kDefaultStaticAtlasSharpness};
bool g_shaderUsingEs3 = false;

GLuint CompileShader(GLenum type, const char* source) {
    const GLuint shader = ::glCreateShader(type);
    if (shader == 0) {
        return 0;
    }
    ::glShaderSource(shader, 1, &source, nullptr);
    ::glCompileShader(shader);
    GLint compiled = GL_FALSE;
    ::glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_FALSE) {
        char logBuf[512]{};
        ::glGetShaderInfoLog(shader, sizeof(logBuf), nullptr, logBuf);
        OH_LOG_ERROR(LOG_APP, "Shader compile failed (type=0x%{public}x): %{public}s",
                     type, logBuf);
        ::glDeleteShader(shader);
        return 0;
    }
    return shader;
}

bool LinkMainShaderProgram(const char* vsSrc, const char* fsSrc, bool isEs3) {
    const GLuint vs = CompileShader(GL_VERTEX_SHADER, vsSrc);
    const GLuint fs = CompileShader(GL_FRAGMENT_SHADER, fsSrc);
    if (vs == 0 || fs == 0) {
        if (vs != 0) ::glDeleteShader(vs);
        if (fs != 0) ::glDeleteShader(fs);
        return false;
    }

    const GLuint prog = ::glCreateProgram();
    if (prog == 0) {
        ::glDeleteShader(vs);
        ::glDeleteShader(fs);
        return false;
    }
    ::glAttachShader(prog, vs);
    ::glAttachShader(prog, fs);
    ::glBindAttribLocation(prog, 0, "aPosition");
    ::glBindAttribLocation(prog, 1, "aColor");
    ::glBindAttribLocation(prog, 2, "aTexCoord");
    ::glBindAttribLocation(prog, 3, "aTexCoord1");
    ::glLinkProgram(prog);
    ::glDeleteShader(vs);
    ::glDeleteShader(fs);

    GLint linked = GL_FALSE;
    ::glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (linked == GL_FALSE) {
        char logBuf[512]{};
        ::glGetProgramInfoLog(prog, sizeof(logBuf), nullptr, logBuf);
        OH_LOG_ERROR(LOG_APP, "Program link failed (es3=%{public}s): %{public}s",
                     isEs3 ? "true" : "false", logBuf);
        ::glDeleteProgram(prog);
        return false;
    }

    g_shader.program = prog;
    g_shader.aPosition = ::glGetAttribLocation(prog, "aPosition");
    g_shader.aColor = ::glGetAttribLocation(prog, "aColor");
    g_shader.aTexCoord = ::glGetAttribLocation(prog, "aTexCoord");
    g_shader.aTexCoord1 = ::glGetAttribLocation(prog, "aTexCoord1");
    g_shader.uMVP = ::glGetUniformLocation(prog, "uMVP");
    g_shader.uTexMatrix = ::glGetUniformLocation(prog, "uTexMatrix");
    g_shader.uTexMatrix1 = ::glGetUniformLocation(prog, "uTexMatrix1");
    g_shader.uPointSize = ::glGetUniformLocation(prog, "uPointSize");
    g_shader.uUseColorArray = ::glGetUniformLocation(prog, "uUseColorArray");
    g_shader.uCurrentColor = ::glGetUniformLocation(prog, "uCurrentColor");
    g_shader.uUseTexture = ::glGetUniformLocation(prog, "uUseTexture");
    g_shader.uTexIsAlpha = ::glGetUniformLocation(prog, "uTexIsAlpha");
    g_shader.uTexture = ::glGetUniformLocation(prog, "uTexture");
    g_shader.uTexEnvMode = ::glGetUniformLocation(prog, "uTexEnvMode");
    g_shader.uSharpBilinearEnabled = ::glGetUniformLocation(prog, "uSharpBilinearEnabled");
    g_shader.uTexSize = ::glGetUniformLocation(prog, "uTexSize");
    g_shader.uTexScale = ::glGetUniformLocation(prog, "uTexScale");
    g_shader.uTexFilterKind = ::glGetUniformLocation(prog, "uTexFilterKind");
    g_shader.uTexMaxTexel = ::glGetUniformLocation(prog, "uTexMaxTexel");
    g_shader.uUseTexture1 = ::glGetUniformLocation(prog, "uUseTexture1");
    g_shader.uTex1IsAlpha = ::glGetUniformLocation(prog, "uTex1IsAlpha");
    g_shader.uTexture1 = ::glGetUniformLocation(prog, "uTexture1");
    g_shader.uTexEnvMode1 = ::glGetUniformLocation(prog, "uTexEnvMode1");
    g_shader.uTex1Size = ::glGetUniformLocation(prog, "uTex1Size");
    g_shader.uTex1Scale = ::glGetUniformLocation(prog, "uTex1Scale");
    g_shader.uTex1FilterKind = ::glGetUniformLocation(prog, "uTex1FilterKind");
    g_shader.uTex1MaxTexel = ::glGetUniformLocation(prog, "uTex1MaxTexel");
    g_shader.uStaticAtlasSharpness = ::glGetUniformLocation(prog, "uStaticAtlasSharpness");
    g_shader.uAlphaTestEnabled = ::glGetUniformLocation(prog, "uAlphaTestEnabled");
    g_shader.uAlphaFunc = ::glGetUniformLocation(prog, "uAlphaFunc");
    g_shader.uAlphaRef = ::glGetUniformLocation(prog, "uAlphaRef");
    g_shaderUsingEs3 = isEs3;
    return true;
}

bool EnsureShaderProgram() {
    if (g_shader.program != 0 && ::glIsProgram(g_shader.program) == GL_TRUE) {
        return true;
    }
    const GLuint savedTestTex = g_shader.testTexture;
    g_shader = ShaderCache{};
    g_shader.testTexture = savedTestTex;

    const int32_t glesMajor = g_glesMajorVersion.load(std::memory_order_acquire);
    if (glesMajor >= 3) {
        if (LinkMainShaderProgram(kVertexShaderEs3Src, kFragmentShaderEs3Src, true)) {
            return true;
        }
        OH_LOG_WARN(LOG_APP,
                    "ES 3.0 (#version 300 es) main shader failed; degrading to ES 2.0 (#version 100)");
        g_glesMajorVersion.store(2, std::memory_order_release);
    }
    return LinkMainShaderProgram(kVertexShaderSrc, kFragmentShaderSrc, false);
}

int EncodeTexEnvMode(uint32_t mode) {
    switch (mode) {
        case gl_const::kReplace: return 1;
        case gl_const::kAdd: return 2;
        case gl_const::kDecal: return 3;
        case gl_const::kModulate:
        default: return 0;
    }
}

int EncodeAlphaFunc(uint32_t func) {
    if (func >= gl_const::kNever && func <= gl_const::kAlways) {
        return static_cast<int>(func - gl_const::kNever);
    }
    return 7; // GL_ALWAYS
}

size_t TypeByteSize(uint32_t type) {
    switch (type) {
        case gl_const::kByte:
        case gl_const::kUnsignedByte:
            return 1;
        case gl_const::kShort:
        case gl_const::kUnsignedShort:
            return 2;
        case gl_const::kFloat:
        case gl_const::kFixed:
        default:
            return 4;
    }
}

const void* OffsetVertexPointer(
    const VertexArrayDesc& arr,
    size_t vertexStart) {
    if (arr.pointer == nullptr || vertexStart == 0) {
        return arr.pointer;
    }
    const size_t step = (arr.stride > 0)
        ? static_cast<size_t>(arr.stride)
        : static_cast<size_t>(arr.size) * TypeByteSize(arr.type);
    return static_cast<const uint8_t*>(arr.pointer) + vertexStart * step;
}

void BindVertexAttrib(
    GLint loc,
    const VertexArrayDesc& arr,
    size_t vertexStart,
    size_t vertexCount,
    bool normalizeNonFloat,
    std::vector<float>* scratch) {
    if (loc < 0 || !arr.enabled || arr.pointer == nullptr) {
        return;
    }
    const void* ptr = OffsetVertexPointer(arr, vertexStart);
    ::glEnableVertexAttribArray(static_cast<GLuint>(loc));
    if (arr.type == gl_const::kFixed) {
        // Convert GLES 1.1 16.16 fixed-point vertices/UVs to tightly packed GL_FLOAT.
        ConvertFixedAttributesToFloat(ptr, arr.size, arr.stride, vertexCount, scratch);
        ::glVertexAttribPointer(static_cast<GLuint>(loc), arr.size, GL_FLOAT, GL_FALSE, 0, scratch->data());
    } else {
        const GLboolean normalized =
            (normalizeNonFloat && arr.type != gl_const::kFloat) ? GL_TRUE : GL_FALSE;
        ::glVertexAttribPointer(
            static_cast<GLuint>(loc),
            arr.size,
            static_cast<GLenum>(arr.type),
            normalized,
            arr.stride,
            ptr);
    }
}

struct ScopedAttribBindings {
    GLint posLoc = -1;
    GLint colLoc = -1;
    GLint texLoc = -1;
    GLint tex1Loc = -1;
    bool posBound = false;
    bool colBound = false;
    bool texBound = false;
    bool tex1Bound = false;

    ~ScopedAttribBindings() {
        if (posBound && posLoc >= 0) ::glDisableVertexAttribArray(static_cast<GLuint>(posLoc));
        if (colBound && colLoc >= 0) ::glDisableVertexAttribArray(static_cast<GLuint>(colLoc));
        if (texBound && texLoc >= 0) ::glDisableVertexAttribArray(static_cast<GLuint>(texLoc));
        if (tex1Bound && tex1Loc >= 0) ::glDisableVertexAttribArray(static_cast<GLuint>(tex1Loc));
    }
};

void ApplyDrawUniforms(
    const DrawStateSnapshot& snap,
    bool sharpBilinearEnabled,
    TextureScale scale0,
    TextureScale scale1,
    TextureSamplePath path0,
    TextureSamplePath path1) {
    ::glUseProgram(g_shader.program);
    if (g_shader.uMVP >= 0) {
        ::glUniformMatrix4fv(g_shader.uMVP, 1, GL_FALSE, snap.mvp.m.data());
    }
    if (g_shader.uTexMatrix >= 0) {
        ::glUniformMatrix4fv(g_shader.uTexMatrix, 1, GL_FALSE, snap.texMatrix.m.data());
    }
    if (g_shader.uTexMatrix1 >= 0) {
        ::glUniformMatrix4fv(g_shader.uTexMatrix1, 1, GL_FALSE, snap.texMatrix1.m.data());
    }
    if (g_shader.uPointSize >= 0) {
        ::glUniform1f(g_shader.uPointSize, snap.pointSize);
    }
    if (g_shader.uUseColorArray >= 0) {
        ::glUniform1i(g_shader.uUseColorArray, snap.useColorArray ? 1 : 0);
    }
    if (g_shader.uCurrentColor >= 0) {
        ::glUniform4fv(g_shader.uCurrentColor, 1, snap.currentColor.data());
    }
    if (g_shader.uSharpBilinearEnabled >= 0) {
        ::glUniform1i(g_shader.uSharpBilinearEnabled, sharpBilinearEnabled ? 1 : 0);
    }
    if (g_shader.uUseTexture >= 0) {
        ::glUniform1i(g_shader.uUseTexture, snap.useTexture ? 1 : 0);
    }
    if (g_shader.uTexIsAlpha >= 0) {
        ::glUniform1i(g_shader.uTexIsAlpha, snap.textureIsAlpha ? 1 : 0);
    }
    if (g_shader.uTexture >= 0) {
        ::glUniform1i(g_shader.uTexture, 0);
    }
    if (g_shader.uTexEnvMode >= 0) {
        ::glUniform1i(g_shader.uTexEnvMode, EncodeTexEnvMode(snap.texEnvMode));
    }
    auto applyUnitFilterUniforms = [](GLint kindLoc, GLint maxTexelLoc,
                                      TextureSamplePath path, const TextureMetadata& meta) {
        if (kindLoc >= 0) {
            ::glUniform1i(kindLoc, static_cast<int>(path));
        }
        if (maxTexelLoc >= 0) {
            const GLint maxX = (meta.contentWidth > 0)
                ? static_cast<GLint>(meta.contentWidth - 1)
                : -1;
            const GLint maxY = (meta.contentHeight > 0)
                ? static_cast<GLint>(meta.contentHeight - 1)
                : -1;
            ::glUniform2i(maxTexelLoc, maxX, maxY);
        }
    };
    if (g_shader.uTexSize >= 0) {
        ::glUniform2f(
            g_shader.uTexSize,
            static_cast<float>(snap.textureMeta.width),
            static_cast<float>(snap.textureMeta.height));
    }
    if (g_shader.uTexScale >= 0) {
        ::glUniform2f(g_shader.uTexScale, scale0.x, scale0.y);
    }
    applyUnitFilterUniforms(g_shader.uTexFilterKind, g_shader.uTexMaxTexel, path0, snap.textureMeta);
    if (g_shader.uUseTexture1 >= 0) {
        ::glUniform1i(g_shader.uUseTexture1, snap.useTexture1 ? 1 : 0);
    }
    if (g_shader.uTex1IsAlpha >= 0) {
        ::glUniform1i(g_shader.uTex1IsAlpha, snap.texture1IsAlpha ? 1 : 0);
    }
    if (g_shader.uTexture1 >= 0) {
        ::glUniform1i(g_shader.uTexture1, 1);
    }
    if (g_shader.uTexEnvMode1 >= 0) {
        ::glUniform1i(g_shader.uTexEnvMode1, EncodeTexEnvMode(snap.texEnvMode1));
    }
    if (g_shader.uTex1Size >= 0) {
        ::glUniform2f(
            g_shader.uTex1Size,
            static_cast<float>(snap.texture1Meta.width),
            static_cast<float>(snap.texture1Meta.height));
    }
    if (g_shader.uTex1Scale >= 0) {
        ::glUniform2f(g_shader.uTex1Scale, scale1.x, scale1.y);
    }
    applyUnitFilterUniforms(g_shader.uTex1FilterKind, g_shader.uTex1MaxTexel, path1, snap.texture1Meta);
    if (g_shader.uStaticAtlasSharpness >= 0) {
        ::glUniform1f(
            g_shader.uStaticAtlasSharpness,
            g_staticAtlasSharpness.load(std::memory_order_acquire));
    }
    if (g_shader.uAlphaTestEnabled >= 0) {
        ::glUniform1i(g_shader.uAlphaTestEnabled, snap.alphaTestEnabled ? 1 : 0);
    }
    if (g_shader.uAlphaFunc >= 0) {
        ::glUniform1i(g_shader.uAlphaFunc, EncodeAlphaFunc(snap.alphaFunc));
    }
    if (g_shader.uAlphaRef >= 0) {
        ::glUniform1f(g_shader.uAlphaRef, snap.alphaRef);
    }
}

// --- 58 GLES 1.1 -> 2.0 Shim C Entrypoints ---

void ShimActiveTexture(GLenum texture) {
    {
        std::lock_guard<std::mutex> lock(g_shimMutex);
        g_state.ActiveTexture(texture);
    }
    ::glActiveTexture(texture);
}

void ShimAlphaFunc(GLenum func, GLclampf ref) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.AlphaFunc(func, ref);
}

void ShimBindTexture(GLenum target, GLuint texture) {
    {
        std::lock_guard<std::mutex> lock(g_shimMutex);
        g_state.BindTexture(target, texture);
    }
    ::glBindTexture(target, texture);
}

void ShimBlendFunc(GLenum sfactor, GLenum dfactor) {
    {
        std::lock_guard<std::mutex> lock(g_shimMutex);
        g_state.BlendFunc(sfactor, dfactor);
    }
    ::glBlendFunc(sfactor, dfactor);
}

void ShimClear(GLbitfield mask) {
    ::glClear(mask);
    MarkFrameDirty();
}

void ShimClearColor(GLclampf red, GLclampf green, GLclampf blue, GLclampf alpha) {
    ::glClearColor(red, green, blue, alpha);
}

void ShimClearColorx(GLclampx red, GLclampx green, GLclampx blue, GLclampx alpha) {
    ::glClearColor(
        core::FixedToFloat(red),
        core::FixedToFloat(green),
        core::FixedToFloat(blue),
        core::FixedToFloat(alpha));
}

void ShimClientActiveTexture(GLenum texture) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.ClientActiveTexture(texture);
}

void ShimColor4x(GLfixed red, GLfixed green, GLfixed blue, GLfixed alpha) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.Color4x(red, green, blue, alpha);
}

void ShimColorPointer(GLint size, GLenum type, GLsizei stride, const GLvoid* pointer) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.ColorPointer(size, type, stride, pointer);
}

void ShimCompressedTexImage2D(
    GLenum target, GLint level, GLenum internalformat,
    GLsizei width, GLsizei height, GLint border, GLsizei imageSize, const GLvoid* data) {
    ::glCompressedTexImage2D(target, level, internalformat, width, height, border, imageSize, data);
}

void ShimCopyTexImage2D(
    GLenum target, GLint level, GLenum internalformat,
    GLint x, GLint y, GLsizei width, GLsizei height, GLint border) {
    ::glCopyTexImage2D(target, level, internalformat, x, y, width, height, border);
}

void ShimCopyTexSubImage2D(
    GLenum target, GLint level, GLint xoffset, GLint yoffset,
    GLint x, GLint y, GLsizei width, GLsizei height) {
    ::glCopyTexSubImage2D(target, level, xoffset, yoffset, x, y, width, height);
}

void ShimDeleteTextures(GLsizei n, const GLuint* textures) {
    if (n > 0 && textures != nullptr) {
        std::lock_guard<std::mutex> lock(g_shimMutex);
        g_state.DeleteTextures(static_cast<size_t>(n), textures);
    }
    ::glDeleteTextures(n, textures);
}

void ShimDepthMask(GLboolean flag) {
    ::glDepthMask(flag);
}

void ShimDisable(GLenum cap) {
    CapRouting routing = CapRouting::kUnsupported;
    {
        std::lock_guard<std::mutex> lock(g_shimMutex);
        routing = g_state.SetCapability(cap, false);
    }
    if (routing == CapRouting::kPassThrough) {
        ::glDisable(cap);
    }
}

void ShimDisableClientState(GLenum array) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.DisableClientState(array);
}

struct ScopedTex0Override {
    GLint prevActiveTex = GL_TEXTURE0;
    GLint prevTex0 = 0;
    bool active = false;

    void Bind(GLuint tex) {
        ::glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActiveTex);
        ::glActiveTexture(GL_TEXTURE0);
        ::glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex0);
        ::glBindTexture(GL_TEXTURE_2D, tex);
        active = true;
    }

    ~ScopedTex0Override() {
        if (active) {
            ::glActiveTexture(GL_TEXTURE0);
            ::glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex0));
            ::glActiveTexture(static_cast<GLenum>(prevActiveTex));
        }
    }
};

template <typename DrawFn>
void ExecuteDrawCall(
    uint32_t drawMode,
    size_t vertexStart,
    size_t vertexCount,
    const void* indices,
    uint32_t indexType,
    int32_t indexCount,
    DrawFn&& drawFn) {
    if (vertexCount == 0) {
        return;
    }
    DrawStateSnapshot snap;
    {
        std::lock_guard<std::mutex> lock(g_shimMutex);
        snap = g_state.BuildDrawState();
    }
    if (!snap.vertexArray.enabled || snap.vertexArray.pointer == nullptr) {
        return;
    }
    if (!EnsureShaderProgram()) {
        return;
    }

    const bool postReady = g_postProcessReady.load(std::memory_order_acquire);
    const int32_t activeGlesMajor = g_glesMajorVersion.load(std::memory_order_acquire);
    const TextureFilterMode effectiveMode = GetEffectiveTextureFilterMode();

    if (activeGlesMajor >= 3 && postReady) {
        g_postProcessor.TrimInactiveFbos(effectiveMode);
    }

    std::vector<float> posScratch;
    std::vector<float> colScratch;
    std::vector<float> texScratch;
    std::vector<float> tex1Scratch;

    // ES 3.0 world-layer offscreen FBO post-processing (MMPX / FSR 1.0).
    // GL_ALPHA font textures, static UI atlases, small dynamic widgets, strips,
    // minified draws, and multi-textured draws are strictly excluded.
    GLuint mmpxOutputTex = 0;
    if (activeGlesMajor >= 3 && postReady &&
        (effectiveMode == TextureFilterMode::kMmpx || effectiveMode == TextureFilterMode::kFsr)) {
        const WorldLayerDrawInfo worldInfo = EvaluateWorldLayerDraw(
            snap, drawMode, vertexStart, vertexCount, indices, indexType, indexCount);
        if (worldInfo.isWorldLayer) {
            if (effectiveMode == TextureFilterMode::kFsr) {
                const GLuint fsrTex = g_postProcessor.RunFsrPass(
                    snap.boundTexture,
                    snap,
                    worldInfo,
                    [&](GLint posLoc, GLint uvLoc) {
                        ScopedAttribBindings easuBindings{posLoc, -1, uvLoc, -1};
                        if (posLoc >= 0) {
                            BindVertexAttrib(posLoc, snap.vertexArray, vertexStart, vertexCount, false, &posScratch);
                            easuBindings.posBound = true;
                        }
                        if (uvLoc >= 0) {
                            BindVertexAttrib(uvLoc, snap.texCoordArray, vertexStart, vertexCount, false, &texScratch);
                            easuBindings.texBound = true;
                        }
                        drawFn();
                    });
                if (fsrTex != 0) {
                    ScopedTex0Override texGuard;
                    texGuard.Bind(fsrTex);
                    g_postProcessor.ApplyFsrPresentUniforms(
                        snap,
                        worldInfo,
                        fsrTex,
                        EncodeTexEnvMode(snap.texEnvMode),
                        EncodeTexEnvMode(snap.texEnvMode1),
                        EncodeAlphaFunc(snap.alphaFunc));
                    const GLint posLoc = g_postProcessor.FsrPresentPosLoc();
                    const GLint colLoc = g_postProcessor.FsrPresentColorLoc();
                    ScopedAttribBindings presentBindings{posLoc, colLoc, -1, -1};
                    if (posLoc >= 0) {
                        BindVertexAttrib(posLoc, snap.vertexArray, vertexStart, vertexCount, false, &posScratch);
                        presentBindings.posBound = true;
                    }
                    if (snap.useColorArray && colLoc >= 0) {
                        BindVertexAttrib(colLoc, snap.colorArray, vertexStart, vertexCount, true, &colScratch);
                        presentBindings.colBound = true;
                    }
                    drawFn();
                    MarkFrameDirty();
                    return;
                }
            } else if (effectiveMode == TextureFilterMode::kMmpx) {
                mmpxOutputTex = g_postProcessor.RunMmpxPass(
                    snap.boundTexture,
                    snap.textureMeta.width,
                    snap.textureMeta.height,
                    worldInfo);
            }
        }
    }

    const bool sharpEnabled = (effectiveMode != TextureFilterMode::kLinear);
    const int32_t shaderGlesMajor = g_shaderUsingEs3 ? 3 : 2;
    TextureScale rawScale0{};
    TextureScale rawScale1{};
    TextureScale scale0{};
    TextureScale scale1{};
    TextureSamplePath path0 = TextureSamplePath::kLinear;
    TextureSamplePath path1 = TextureSamplePath::kLinear;
    if (sharpEnabled) {
        if (snap.useTexture && !snap.textureIsAlpha &&
            snap.textureMeta.width > 0 && snap.textureMeta.height > 0) {
            rawScale0 = ComputeDrawTextureScale(
                snap, 0, drawMode, vertexStart, vertexCount, indices, indexType, indexCount);
            if (mmpxOutputTex != 0) {
                // MMPX already doubled the texture resolution (2*texW x 2*texH).
                rawScale0.x *= 0.5f;
                rawScale0.y *= 0.5f;
            }
            path0 = ResolveTextureSamplePath(
                effectiveMode, shaderGlesMajor, snap.textureIsAlpha, snap.textureMeta, rawScale0);
            scale0 = ClampSharpBilinearScale(rawScale0);
        }
        if (snap.useTexture1 && !snap.texture1IsAlpha &&
            snap.texture1Meta.width > 0 && snap.texture1Meta.height > 0) {
            rawScale1 = ComputeDrawTextureScale(
                snap, 1, drawMode, vertexStart, vertexCount, indices, indexType, indexCount);
            path1 = ResolveTextureSamplePath(
                effectiveMode, shaderGlesMajor, snap.texture1IsAlpha, snap.texture1Meta, rawScale1);
            scale1 = ClampSharpBilinearScale(rawScale1);
        }
    }

    ScopedTex0Override mmpxTexGuard;
    if (mmpxOutputTex != 0) {
        mmpxTexGuard.Bind(mmpxOutputTex);
        snap.textureMeta.width *= 2;
        snap.textureMeta.height *= 2;
        if (snap.textureMeta.contentWidth > 0) snap.textureMeta.contentWidth *= 2;
        if (snap.textureMeta.contentHeight > 0) snap.textureMeta.contentHeight *= 2;
        // MMPX output is always a dynamic world-layer texture, never static RGBA adaptive.
        path0 = (path0 == TextureSamplePath::kStaticAtlasAdaptive)
            ? TextureSamplePath::kSharpBilinear
            : path0;
    }

    ApplyDrawUniforms(snap, sharpEnabled, scale0, scale1, path0, path1);

    ScopedAttribBindings bindings{
        g_shader.aPosition, g_shader.aColor, g_shader.aTexCoord, g_shader.aTexCoord1};

    BindVertexAttrib(g_shader.aPosition, snap.vertexArray, vertexStart, vertexCount, false, &posScratch);
    bindings.posBound = (g_shader.aPosition >= 0);
    if (snap.useColorArray && g_shader.aColor >= 0) {
        BindVertexAttrib(g_shader.aColor, snap.colorArray, vertexStart, vertexCount, true, &colScratch);
        bindings.colBound = true;
    }
    if (snap.useTexture && g_shader.aTexCoord >= 0) {
        BindVertexAttrib(g_shader.aTexCoord, snap.texCoordArray, vertexStart, vertexCount, false, &texScratch);
        bindings.texBound = true;
    }
    if (snap.useTexture1 && g_shader.aTexCoord1 >= 0) {
        BindVertexAttrib(g_shader.aTexCoord1, snap.texCoordArray1, vertexStart, vertexCount, false, &tex1Scratch);
        bindings.tex1Bound = true;
    }

    drawFn();
    MarkFrameDirty();
}

void ShimDrawArrays(GLenum mode, GLint first, GLsizei count) {
    if (count <= 0 || first < 0) {
        return;
    }
    ExecuteDrawCall(
        mode,
        static_cast<size_t>(first),
        static_cast<size_t>(count),
        nullptr,
        0,
        0,
        [mode, count]() {
            ::glDrawArrays(mode, 0, count);
        });
}

void ShimDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid* indices) {
    if (count <= 0 || indices == nullptr) {
        return;
    }
    const size_t vertCount = MaxElementIndex(indices, type, count) + 1;
    ExecuteDrawCall(mode, 0, vertCount, indices, type, count, [mode, count, type, indices]() {
        ::glDrawElements(mode, count, type, indices);
    });
}

void ShimEnable(GLenum cap) {
    CapRouting routing = CapRouting::kUnsupported;
    {
        std::lock_guard<std::mutex> lock(g_shimMutex);
        routing = g_state.SetCapability(cap, true);
    }
    if (routing == CapRouting::kPassThrough) {
        ::glEnable(cap);
    }
}

void ShimEnableClientState(GLenum array) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.EnableClientState(array);
}

void ShimFinish() {
    ::glFinish();
}

void ShimFrustumx(
    GLfixed left, GLfixed right, GLfixed bottom, GLfixed top, GLfixed zNear, GLfixed zFar) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.Frustumx(left, right, bottom, top, zNear, zFar);
}

void ShimGenTextures(GLsizei n, GLuint* textures) {
    ::glGenTextures(n, textures);
}

GLenum ShimGetError() {
    return ::glGetError();
}

void ShimGetFixedv(GLenum pname, GLfixed* params) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    if (!g_state.GetFixedv(pname, params)) {
        OH_LOG_WARN(LOG_APP, "Unhandled glGetFixedv(pname=0x%{public}x)", pname);
    }
}

void ShimGetIntegerv(GLenum pname, GLint* params) {
    {
        std::lock_guard<std::mutex> lock(g_shimMutex);
        if (g_state.GetIntegerv(pname, params)) {
            return;
        }
    }
    ::glGetIntegerv(pname, params);
}

void ShimGetPointerv(GLenum pname, GLvoid** params) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    if (!g_state.GetPointerv(pname, params) && params != nullptr) {
        *params = nullptr;
    }
}

GLboolean ShimIsEnabled(GLenum cap) {
    bool handledLocally = false;
    bool enabled = false;
    {
        std::lock_guard<std::mutex> lock(g_shimMutex);
        enabled = g_state.IsEnabled(cap, &handledLocally);
    }
    if (handledLocally) {
        return enabled ? GL_TRUE : GL_FALSE;
    }
    return ::glIsEnabled(cap);
}

void ShimLightxv(GLenum light, GLenum pname, const GLfixed* params) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.Lightxv(light, pname, params);
}

void ShimLineWidthx(GLfixed width) {
    float fwidth = 1.0f;
    {
        std::lock_guard<std::mutex> lock(g_shimMutex);
        fwidth = g_state.LineWidthx(width);
    }
    ::glLineWidth(fwidth);
}

void ShimLoadIdentity() {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.LoadIdentity();
}

void ShimLoadMatrixf(const GLfloat* m) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.LoadMatrixf(m);
}

void ShimLoadMatrixx(const GLfixed* m) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.LoadMatrixx(m);
}

void ShimMatrixMode(GLenum mode) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.MatrixMode(mode);
}

void ShimMultMatrixx(const GLfixed* m) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.MultMatrixx(m);
}

void ShimNormalPointer(GLenum type, GLsizei stride, const GLvoid* pointer) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.NormalPointer(type, stride, pointer);
}

void ShimOrthox(
    GLfixed left, GLfixed right, GLfixed bottom, GLfixed top, GLfixed zNear, GLfixed zFar) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.Orthox(left, right, bottom, top, zNear, zFar);
}

void ShimPointSizex(GLfixed size) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.PointSizex(size);
}

void ShimPopMatrix() {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    if (!g_state.PopMatrix()) {
        OH_LOG_WARN(LOG_APP, "glPopMatrix underflow ignored");
    }
}

void ShimPushMatrix() {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    if (!g_state.PushMatrix()) {
        OH_LOG_WARN(LOG_APP, "glPushMatrix overflow ignored (max=%{public}zu)", kMaxMatrixStackDepth);
    }
}

void ShimRotatex(GLfixed angle, GLfixed x, GLfixed y, GLfixed z) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.Rotatex(angle, x, y, z);
}

void ShimScalex(GLfixed x, GLfixed y, GLfixed z) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.Scalex(x, y, z);
}

void ShimScissor(GLint x, GLint y, GLsizei width, GLsizei height) {
    int32_t clampedW = 0;
    int32_t clampedH = 0;
    {
        std::lock_guard<std::mutex> lock(g_shimMutex);
        g_state.Scissor(x, y, width, height, &clampedW, &clampedH);
    }
    ::glScissor(x, y, clampedW, clampedH);
}

void ShimShadeModel(GLenum mode) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.ShadeModel(mode);
}

void ShimStencilMask(GLuint mask) {
    ::glStencilMask(mask);
}

void ShimTexCoordPointer(GLint size, GLenum type, GLsizei stride, const GLvoid* pointer) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.TexCoordPointer(size, type, stride, pointer);
}

void ShimTexEnvf(GLenum target, GLenum pname, GLfloat param) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.TexEnvf(target, pname, param);
}

void ShimTexEnvx(GLenum target, GLenum pname, GLfixed param) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.TexEnvx(target, pname, param);
}

void ShimTexEnvxv(GLenum target, GLenum pname, const GLfixed* params) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.TexEnvxv(target, pname, params);
}

const GLvoid* MaybeDilateStaticRgbaPixels(
    GLenum target,
    GLint level,
    GLint xoffset,
    GLint yoffset,
    GLsizei width,
    GLsizei height,
    GLenum format,
    GLenum type,
    const GLvoid* pixels,
    uint32_t priorSubImageUpdateCount,
    std::vector<uint8_t>* scratch) {
    const int32_t maxTexSize = g_maxTextureSize.load(std::memory_order_acquire);
    if (!ShouldDilateStaticRgbaUpload(
            static_cast<uint32_t>(target),
            static_cast<int32_t>(level),
            static_cast<int32_t>(xoffset),
            static_cast<int32_t>(yoffset),
            static_cast<int32_t>(width),
            static_cast<int32_t>(height),
            static_cast<uint32_t>(format),
            static_cast<uint32_t>(type),
            pixels,
            priorSubImageUpdateCount,
            maxTexSize)) {
        return pixels;
    }
    const auto* src = static_cast<const uint8_t*>(pixels);
    if (!HasDilatableTransparentEdge(src, static_cast<int32_t>(width), static_cast<int32_t>(height))) {
        return pixels;
    }
    const size_t byteCount = static_cast<size_t>(width) * static_cast<size_t>(height) * 4U;
    scratch->assign(src, src + byteCount);
    DilateRgbaTransparentEdges(
        scratch->data(),
        static_cast<int32_t>(width),
        static_cast<int32_t>(height),
        kDefaultEdgeDilationIterations);
    return scratch->data();
}

void ShimTexImage2D(
    GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height,
    GLint border, GLenum format, GLenum type, const GLvoid* pixels) {
    {
        std::lock_guard<std::mutex> lock(g_shimMutex);
        g_state.TexImage2D(target, level, internalformat, width, height, format);
    }
    // GLES 2.0 requires internalformat == format (unlike desktop GL 1..4 or sized formats).
    const GLint gl2InternalFormat = (internalformat != static_cast<GLint>(format))
        ? static_cast<GLint>(format)
        : internalformat;
    std::vector<uint8_t> dilatedScratch;
    const GLvoid* uploadPixels = MaybeDilateStaticRgbaPixels(
        target, level, 0, 0, width, height, format, type, pixels, 0, &dilatedScratch);
    ::glTexImage2D(target, level, gl2InternalFormat, width, height, border, format, type, uploadPixels);
}

void ShimTexParameterf(GLenum target, GLenum pname, GLfloat param) {
    ::glTexParameterf(target, pname, param);
}

void ShimTexParameteri(GLenum target, GLenum pname, GLint param) {
    ::glTexParameteri(target, pname, param);
}

void ShimTexParameterx(GLenum target, GLenum pname, GLfixed param) {
    ::glTexParameteri(target, pname, static_cast<GLint>(param));
}

void ShimTexSubImage2D(
    GLenum target, GLint level, GLint xoffset, GLint yoffset,
    GLsizei width, GLsizei height, GLenum format, GLenum type, const GLvoid* pixels) {
    uint32_t priorUpdates = 0;
    {
        std::lock_guard<std::mutex> lock(g_shimMutex);
        priorUpdates = g_state.ActiveTextureMetadata(target).subImageUpdateCount;
        g_state.TexSubImage2D(
            target,
            level,
            static_cast<int32_t>(xoffset),
            static_cast<int32_t>(yoffset),
            static_cast<int32_t>(width),
            static_cast<int32_t>(height));
    }
    std::vector<uint8_t> dilatedScratch;
    const GLvoid* uploadPixels = MaybeDilateStaticRgbaPixels(
        target, level, xoffset, yoffset, width, height, format, type, pixels, priorUpdates, &dilatedScratch);
    ::glTexSubImage2D(target, level, xoffset, yoffset, width, height, format, type, uploadPixels);
}

void ShimTranslatex(GLfixed x, GLfixed y, GLfixed z) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.Translatex(x, y, z);
}

void ShimVertexPointer(GLint size, GLenum type, GLsizei stride, const GLvoid* pointer) {
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state.VertexPointer(size, type, stride, pointer);
}

void ShimViewport(GLint x, GLint y, GLsizei width, GLsizei height) {
    {
        std::lock_guard<std::mutex> lock(g_shimMutex);
        g_state.Viewport(x, y, width, height);
    }
    ::glViewport(x, y, width, height);
}

template <typename T>
uintptr_t FnAddr(T fn) {
    return reinterpret_cast<uintptr_t>(fn);
}

struct GlesShimEntry {
    const char* name;
    uintptr_t address;
};

const std::array<GlesShimEntry, kExpectedGlesImportCount>& GetShimEntries() {
    static const std::array<GlesShimEntry, kExpectedGlesImportCount> kEntries = {{
        {"glActiveTexture", FnAddr(&ShimActiveTexture)},
        {"glAlphaFunc", FnAddr(&ShimAlphaFunc)},
        {"glBindTexture", FnAddr(&ShimBindTexture)},
        {"glBlendFunc", FnAddr(&ShimBlendFunc)},
        {"glClear", FnAddr(&ShimClear)},
        {"glClearColor", FnAddr(&ShimClearColor)},
        {"glClearColorx", FnAddr(&ShimClearColorx)},
        {"glClientActiveTexture", FnAddr(&ShimClientActiveTexture)},
        {"glColor4x", FnAddr(&ShimColor4x)},
        {"glColorPointer", FnAddr(&ShimColorPointer)},
        {"glCompressedTexImage2D", FnAddr(&ShimCompressedTexImage2D)},
        {"glCopyTexImage2D", FnAddr(&ShimCopyTexImage2D)},
        {"glCopyTexSubImage2D", FnAddr(&ShimCopyTexSubImage2D)},
        {"glDeleteTextures", FnAddr(&ShimDeleteTextures)},
        {"glDepthMask", FnAddr(&ShimDepthMask)},
        {"glDisable", FnAddr(&ShimDisable)},
        {"glDisableClientState", FnAddr(&ShimDisableClientState)},
        {"glDrawArrays", FnAddr(&ShimDrawArrays)},
        {"glDrawElements", FnAddr(&ShimDrawElements)},
        {"glEnable", FnAddr(&ShimEnable)},
        {"glEnableClientState", FnAddr(&ShimEnableClientState)},
        {"glFinish", FnAddr(&ShimFinish)},
        {"glFrustumx", FnAddr(&ShimFrustumx)},
        {"glGenTextures", FnAddr(&ShimGenTextures)},
        {"glGetError", FnAddr(&ShimGetError)},
        {"glGetFixedv", FnAddr(&ShimGetFixedv)},
        {"glGetIntegerv", FnAddr(&ShimGetIntegerv)},
        {"glGetPointerv", FnAddr(&ShimGetPointerv)},
        {"glIsEnabled", FnAddr(&ShimIsEnabled)},
        {"glLightxv", FnAddr(&ShimLightxv)},
        {"glLineWidthx", FnAddr(&ShimLineWidthx)},
        {"glLoadIdentity", FnAddr(&ShimLoadIdentity)},
        {"glLoadMatrixf", FnAddr(&ShimLoadMatrixf)},
        {"glLoadMatrixx", FnAddr(&ShimLoadMatrixx)},
        {"glMatrixMode", FnAddr(&ShimMatrixMode)},
        {"glMultMatrixx", FnAddr(&ShimMultMatrixx)},
        {"glNormalPointer", FnAddr(&ShimNormalPointer)},
        {"glOrthox", FnAddr(&ShimOrthox)},
        {"glPointSizex", FnAddr(&ShimPointSizex)},
        {"glPopMatrix", FnAddr(&ShimPopMatrix)},
        {"glPushMatrix", FnAddr(&ShimPushMatrix)},
        {"glRotatex", FnAddr(&ShimRotatex)},
        {"glScalex", FnAddr(&ShimScalex)},
        {"glScissor", FnAddr(&ShimScissor)},
        {"glShadeModel", FnAddr(&ShimShadeModel)},
        {"glStencilMask", FnAddr(&ShimStencilMask)},
        {"glTexCoordPointer", FnAddr(&ShimTexCoordPointer)},
        {"glTexEnvf", FnAddr(&ShimTexEnvf)},
        {"glTexEnvx", FnAddr(&ShimTexEnvx)},
        {"glTexEnvxv", FnAddr(&ShimTexEnvxv)},
        {"glTexImage2D", FnAddr(&ShimTexImage2D)},
        {"glTexParameterf", FnAddr(&ShimTexParameterf)},
        {"glTexParameteri", FnAddr(&ShimTexParameteri)},
        {"glTexParameterx", FnAddr(&ShimTexParameterx)},
        {"glTexSubImage2D", FnAddr(&ShimTexSubImage2D)},
        {"glTranslatex", FnAddr(&ShimTranslatex)},
        {"glVertexPointer", FnAddr(&ShimVertexPointer)},
        {"glViewport", FnAddr(&ShimViewport)},
    }};
    return kEntries;
}

GLuint EnsureTestTexture() {
    if (g_shader.testTexture != 0 && ::glIsTexture(g_shader.testTexture) == GL_TRUE) {
        return g_shader.testTexture;
    }
    constexpr std::array<uint8_t, 16> kCheckerRgba = {
        255, 255, 255, 255,   80, 180, 255, 255,
         80, 180, 255, 255,  255, 255, 255, 255,
    };
    GLuint tex = 0;
    ::glGenTextures(1, &tex);
    ::glBindTexture(GL_TEXTURE_2D, tex);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    ::glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, kCheckerRgba.data());
    g_shader.testTexture = tex;
    return tex;
}

} // namespace

void RegisterGlesShimSymbols(loader::SymbolRouter& router) {
    const auto& entries = GetShimEntries();
    for (const auto& entry : entries) {
        router.RegisterGlesShim(entry.name, entry.address);
    }
}

bool InitializeGlesShim(int32_t glesMajorVersion) {
    g_frameDirty.store(false, std::memory_order_release);
    const int32_t normalizedMajor = (glesMajorVersion >= 3) ? 3 : 2;
    g_glesMajorVersion.store(normalizedMajor, std::memory_order_release);
    GLint maxTexSize = 0;
    ::glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTexSize);
    g_maxTextureSize.store(static_cast<int32_t>(maxTexSize), std::memory_order_release);
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_state = GlesStateMachine{};
    if (!EnsureShaderProgram()) {
        OH_LOG_ERROR(LOG_APP, "InitializeGlesShim failed to compile/link shader program");
        return false;
    }
    bool postReady = false;
    if (g_shaderUsingEs3 && g_glesMajorVersion.load(std::memory_order_acquire) >= 3) {
        postReady = g_postProcessor.Initialize();
        if (!postReady) {
            OH_LOG_WARN(LOG_APP,
                        "ES 3.0 post-processing init failed; MMPX/FSR will fall back to Sharp-Bilinear");
        }
    } else {
        g_postProcessor.ResetHandles();
    }
    g_postProcessReady.store(postReady, std::memory_order_release);
    OH_LOG_INFO(LOG_APP,
                "GLES 1.1 -> %{public}d.0 shim initialized (program=%{public}u, glsl=%{public}s, postProcess=%{public}s)",
                g_glesMajorVersion.load(std::memory_order_acquire),
                g_shader.program,
                g_shaderUsingEs3 ? "300 es" : "100",
                postReady ? "READY" : "OFF");
    return true;
}

void DestroyGlesShimResources() {
    g_frameDirty.store(false, std::memory_order_release);
    g_postProcessReady.store(false, std::memory_order_release);
    g_glesMajorVersion.store(0, std::memory_order_release);
    g_maxTextureSize.store(0, std::memory_order_release);
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_postProcessor.DestroyResources();
    if (g_shader.program != 0) {
        ::glDeleteProgram(g_shader.program);
    }
    if (g_shader.testTexture != 0) {
        ::glDeleteTextures(1, &g_shader.testTexture);
    }
    g_shader = ShaderCache{};
    g_shaderUsingEs3 = false;
    g_state = GlesStateMachine{};
}

void ResetGlesShimContext() {
    // Only zero out handles; EGLContext may already be destroyed/unbound.
    g_frameDirty.store(false, std::memory_order_release);
    g_postProcessReady.store(false, std::memory_order_release);
    g_glesMajorVersion.store(0, std::memory_order_release);
    g_maxTextureSize.store(0, std::memory_order_release);
    std::lock_guard<std::mutex> lock(g_shimMutex);
    g_postProcessor.ResetHandles();
    g_shader = ShaderCache{};
    g_shaderUsingEs3 = false;
    g_state = GlesStateMachine{};
}

int32_t GetActiveGlesMajorVersion() {
    return g_glesMajorVersion.load(std::memory_order_acquire);
}

void MarkFrameDirty() {
    g_frameDirty.store(true, std::memory_order_release);
}

bool ConsumeFrameDirty() {
    return g_frameDirty.exchange(false, std::memory_order_acq_rel);
}

void SetTextureFilterMode(TextureFilterMode mode) {
    const TextureFilterMode clamped = ClampTextureFilterMode(static_cast<int32_t>(mode));
    g_filterMode.store(static_cast<int32_t>(clamped), std::memory_order_release);
}

TextureFilterMode GetTextureFilterMode() {
    return ClampTextureFilterMode(g_filterMode.load(std::memory_order_acquire));
}

TextureFilterMode GetEffectiveTextureFilterMode() {
    const int32_t major = g_glesMajorVersion.load(std::memory_order_acquire);
    const bool postReady = g_postProcessReady.load(std::memory_order_acquire);
    const int32_t effectiveMajor = (major >= 3 && postReady) ? 3 : 2;
    return ResolveEffectiveFilterMode(GetTextureFilterMode(), effectiveMajor);
}

void SetSharpBilinearEnabled(bool enabled) {
    SetTextureFilterMode(enabled ? TextureFilterMode::kSharpBilinear : TextureFilterMode::kLinear);
}

void SetStaticAtlasSharpness(float sharpness) {
    g_staticAtlasSharpness.store(ClampStaticAtlasSharpness(sharpness), std::memory_order_release);
}

float GetStaticAtlasSharpness() {
    return ClampStaticAtlasSharpness(g_staticAtlasSharpness.load(std::memory_order_acquire));
}

bool IsSharpBilinearEnabled() {
    return GetTextureFilterMode() != TextureFilterMode::kLinear;
}

void DrawShimTestPrimitive(int32_t viewportWidth, int32_t viewportHeight) {
    if (viewportWidth <= 0 || viewportHeight <= 0) {
        return;
    }
    const GLuint tex = EnsureTestTexture();

    ShimViewport(0, 0, viewportWidth, viewportHeight);
    ShimMatrixMode(gl_const::kProjection);
    ShimPushMatrix();
    ShimLoadIdentity();
    ShimOrthox(
        0,
        core::FloatToFixed(static_cast<float>(viewportWidth)),
        core::FloatToFixed(static_cast<float>(viewportHeight)),
        0,
        core::FloatToFixed(-1.0f),
        core::FloatToFixed(1.0f));

    ShimMatrixMode(gl_const::kModelview);
    ShimPushMatrix();
    ShimLoadIdentity();

    const float quadSize = 96.0f;
    const float margin = 24.0f;
    const float x0 = static_cast<float>(viewportWidth) - quadSize - margin;
    const float y0 = static_cast<float>(viewportHeight) - quadSize - margin;
    const float x1 = x0 + quadSize;
    const float y1 = y0 + quadSize;

    const std::array<GLfixed, 8> verts = {
        core::FloatToFixed(x0), core::FloatToFixed(y0),
        core::FloatToFixed(x1), core::FloatToFixed(y0),
        core::FloatToFixed(x0), core::FloatToFixed(y1),
        core::FloatToFixed(x1), core::FloatToFixed(y1),
    };
    const std::array<GLfixed, 8> uvs = {
        0, 0,
        core::FloatToFixed(1.0f), 0,
        0, core::FloatToFixed(1.0f),
        core::FloatToFixed(1.0f), core::FloatToFixed(1.0f),
    };
    const std::array<uint8_t, 16> colors = {
        255, 255, 255, 230,
        255, 220, 120, 230,
        120, 230, 255, 230,
        255, 255, 255, 230,
    };

    ShimEnable(gl_const::kBlend);
    ShimBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    ShimEnable(gl_const::kTexture2D);
    ShimBindTexture(GL_TEXTURE_2D, tex);
    ShimTexEnvx(gl_const::kTextureEnv, gl_const::kTextureEnvMode, static_cast<GLfixed>(gl_const::kModulate));

    ShimEnableClientState(gl_const::kVertexArray);
    ShimEnableClientState(gl_const::kColorArray);
    ShimClientActiveTexture(gl_const::kTexture0);
    ShimEnableClientState(gl_const::kTextureCoordArray);

    ShimVertexPointer(2, gl_const::kFixed, 0, verts.data());
    ShimColorPointer(4, gl_const::kUnsignedByte, 0, colors.data());
    ShimTexCoordPointer(2, gl_const::kFixed, 0, uvs.data());

    ShimDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    ShimDisableClientState(gl_const::kTextureCoordArray);
    ShimDisableClientState(gl_const::kColorArray);
    ShimDisableClientState(gl_const::kVertexArray);
    ShimDisable(gl_const::kTexture2D);
    ShimDisable(gl_const::kBlend);

    ShimMatrixMode(gl_const::kModelview);
    ShimPopMatrix();
    ShimMatrixMode(gl_const::kProjection);
    ShimPopMatrix();
}

} // namespace inotia4::bridge::gles_shim
