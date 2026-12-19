#include "bridge/gles_shim/gles_post_process.h"

#include <hilog/log.h>

#include <algorithm>
#include <cmath>

#undef LOG_DOMAIN
#undef LOG_TAG
#define LOG_DOMAIN 0x0000
#define LOG_TAG "Inotia4PostProc"

namespace inotia4::bridge::gles_shim {
namespace {

// Fullscreen triangle covering NDC [-1, 1] x [-1, 1] without needing a VBO or index buffer.
constexpr float kFullscreenTriangle[6] = {
    -1.0f, -1.0f,
     3.0f, -1.0f,
    -1.0f,  3.0f,
};

// FSR 1.0 RCAS sharpness attenuation in stops (0.0 = sharpest, 2.0 = gentle).
// exp2(-0.25) ~= 0.8409 gives crisp pixel-art edges without excessive halos.
constexpr float kFsrRcasSharpnessStops = 0.25f;

constexpr char kFullscreenVsSrc[] = R"(#version 300 es
in vec2 aPosition;
void main() {
    gl_Position = vec4(aPosition, 0.0, 1.0);
}
)";

// 2x MMPX (Morgan McGuire & Mara 2021) style-preserving pixel-art upscaler.
// Uses mediump (FP16) for color/luma comparisons and highp int for texelFetch coordinates.
constexpr char kMmpxFsSrc[] = R"(#version 300 es
precision mediump float;
precision highp int;

uniform sampler2D uSourceTex;
uniform ivec2 uSrcMinTexel;
uniform ivec2 uSrcMaxTexel;

out vec4 fragColor;

vec4 fetchPx(ivec2 p) {
    return texelFetch(uSourceTex, clamp(p, uSrcMinTexel, uSrcMaxTexel), 0);
}

bool same(vec4 a, vec4 b) {
    vec4 d = abs(a - b);
    return (d.r + d.g + d.b + d.a) < 0.006;
}

float luma(vec4 c) {
    return dot(c.rgb, vec3(0.299, 0.587, 0.114)) * (0.25 + 0.75 * c.a);
}

bool allEq2(vec4 x, vec4 a, vec4 b) {
    return same(x, a) && same(x, b);
}

bool anyEq3(vec4 x, vec4 a, vec4 b, vec4 c) {
    return same(x, a) || same(x, b) || same(x, c);
}

bool noneEq2(vec4 x, vec4 a, vec4 b) {
    return !same(x, a) && !same(x, b);
}

void main() {
    ivec2 outP = ivec2(gl_FragCoord.xy);
    ivec2 srcP = outP >> 1;
    ivec2 sub = outP & 1;

    vec4 E = fetchPx(srcP);
    vec4 B = fetchPx(srcP + ivec2( 0, -1));
    vec4 D = fetchPx(srcP + ivec2(-1,  0));
    vec4 F = fetchPx(srcP + ivec2( 1,  0));
    vec4 H = fetchPx(srcP + ivec2( 0,  1));

    // Fast path for flat regions (huge fill-rate win on tiled mobile GPUs).
    if (same(E, B) && same(E, D) && same(E, F) && same(E, H)) {
        fragColor = E;
        return;
    }

    vec4 A = fetchPx(srcP + ivec2(-1, -1));
    vec4 C = fetchPx(srcP + ivec2( 1, -1));
    vec4 G = fetchPx(srcP + ivec2(-1,  1));
    vec4 I = fetchPx(srcP + ivec2( 1,  1));

    vec4 P = fetchPx(srcP + ivec2( 0, -2));
    vec4 Q = fetchPx(srcP + ivec2(-2,  0));
    vec4 R = fetchPx(srcP + ivec2( 2,  0));
    vec4 S = fetchPx(srcP + ivec2( 0,  2));

    float Bl = luma(B);
    float Dl = luma(D);
    float El = luma(E);
    float Fl = luma(F);
    float Hl = luma(H);

    vec4 J = E;
    vec4 K = E;
    vec4 L = E;
    vec4 M = E;

    // 1:1 slope rules (round 90-degree corners while keeping straight edges sharp).
    if ((same(D, B) && !same(D, H) && !same(D, F)) &&
        (El >= Dl || same(E, A)) &&
        anyEq3(E, A, C, G) &&
        ((El < Dl) || !same(A, D) || !same(E, P) || !same(E, Q))) {
        J = D;
    }
    if ((same(B, F) && !same(B, D) && !same(B, H)) &&
        (El >= Bl || same(E, C)) &&
        anyEq3(E, A, C, I) &&
        ((El < Bl) || !same(C, B) || !same(E, P) || !same(E, R))) {
        K = F;
    }
    if ((same(H, D) && !same(H, F) && !same(H, B)) &&
        (El >= Hl || same(E, G)) &&
        anyEq3(E, A, G, I) &&
        ((El < Hl) || !same(G, H) || !same(E, S) || !same(E, Q))) {
        L = D;
    }
    if ((same(F, H) && !same(F, B) && !same(F, D)) &&
        (El >= Fl || same(E, I)) &&
        anyEq3(E, C, G, I) &&
        ((El < Fl) || !same(I, H) || !same(E, R) || !same(E, S))) {
        M = F;
    }

    // 2:1 slope extension rules (smooth shallow staircases without smearing L-corners or thin lines).
    if (!same(B, H) && !same(D, F)) {
        // Horizontal 2:1 slopes extending into adjacent quadrant on the flat run.
        if (same(D, H) && !same(E, D) && same(H, I) && same(D, Q) &&
            allEq2(E, B, F) && !same(D, G)) {
            M = H;
        }
        if (same(F, H) && !same(E, F) && same(H, G) && same(F, R) &&
            allEq2(E, B, D) && !same(F, I)) {
            L = H;
        }
        if (same(D, B) && !same(E, D) && same(B, C) && same(D, Q) &&
            allEq2(E, H, F) && !same(D, A)) {
            K = B;
        }
        if (same(B, F) && !same(E, B) && same(B, A) && same(F, R) &&
            allEq2(E, D, H) && !same(B, C)) {
            J = B;
        }
        // Vertical 2:1 slopes.
        if (same(B, F) && !same(E, B) && same(F, I) && same(B, P) &&
            allEq2(E, D, H) && !same(B, C)) {
            M = F;
        }
        if (same(D, B) && !same(E, D) && same(D, G) && same(B, P) &&
            allEq2(E, F, H) && !same(D, A)) {
            L = D;
        }
        if (same(F, H) && !same(E, F) && same(F, C) && same(H, S) &&
            allEq2(E, B, D) && !same(F, I)) {
            K = F;
        }
        if (same(D, H) && !same(E, D) && same(D, A) && same(H, S) &&
            allEq2(E, B, F) && !same(D, G)) {
            J = D;
        }
    }

    // Intersection rules for 2:1 slopes and thin lines.
    if (!same(E, F) && same(D, B) && same(D, H) && !same(D, F) && same(B, A) && same(H, G)) {
        if (noneEq2(E, A, G)) {
            if (same(E, I) && same(E, C)) {
                J = E;
                L = E;
            }
        }
    }
    if (!same(E, D) && same(F, B) && same(F, H) && !same(F, D) && same(B, C) && same(H, I)) {
        if (noneEq2(E, C, I)) {
            if (same(E, A) && same(E, G)) {
                K = E;
                M = E;
            }
        }
    }

    if (sub.y == 0) {
        fragColor = (sub.x == 0) ? J : K;
    } else {
        fragColor = (sub.x == 0) ? L : M;
    }
}
)";

// AMD FidelityFX FSR 1.0 Pass 1: EASU (Edge-Adaptive Spatial Upsampling).
// Uses highp for UV/texel coordinates and mediump (FP16) for edge math & tap accumulation.
constexpr char kFsrEasuVsSrc[] = R"(#version 300 es
in vec4 aPosition;
in vec2 aTexCoord;
uniform mat4 uMVP;
uniform mat4 uTexMatrix;
out highp vec2 vTexCoord;
void main() {
    gl_Position = uMVP * aPosition;
    vTexCoord = (uTexMatrix * vec4(aTexCoord, 0.0, 1.0)).xy;
}
)";

constexpr char kFsrEasuFsSrc[] = R"(#version 300 es
precision mediump float;
precision highp int;

uniform sampler2D uSourceTex;
uniform ivec2 uSrcMinTexel;
uniform ivec2 uSrcMaxTexel;

in highp vec2 vTexCoord;
out vec4 fragColor;

vec4 fetchPx(ivec2 p) {
    return texelFetch(uSourceTex, clamp(p, uSrcMinTexel, uSrcMaxTexel), 0);
}

float easuLuma(vec3 c) {
    return 0.25 * c.r + 0.5 * c.g + 0.25 * c.b;
}

void easuSet(
    inout vec2 dir,
    inout float len,
    vec2 pp,
    bool biS, bool biT, bool biU, bool biV,
    float lA, float lB, float lC, float lD, float lE) {
    float w = 0.0;
    if (biS) w = (1.0 - pp.x) * (1.0 - pp.y);
    if (biT) w = pp.x * (1.0 - pp.y);
    if (biU) w = (1.0 - pp.x) * pp.y;
    if (biV) w = pp.x * pp.y;

    float lA2 = lA;
    float lB2 = lB;
    float lC2 = lC;
    float lD2 = lD;
    float lE2 = lE;

    // Horizontal edge estimation.
    float dc = lD2 - lC2;
    float cb = lC2 - lB2;
    float lenX = max(abs(dc), abs(cb));
    float dirX = lD2 - lB2;
    dir.x += dirX * w;
    lenX = clamp(abs(dirX) / max(lenX, 1e-4), 0.0, 1.0);
    lenX *= lenX;
    len += lenX * w;

    // Vertical edge estimation.
    float ec = lE2 - lC2;
    float ca = lC2 - lA2;
    float lenY = max(abs(ec), abs(ca));
    float dirY = lE2 - lA2;
    dir.y += dirY * w;
    lenY = clamp(abs(dirY) / max(lenY, 1e-4), 0.0, 1.0);
    lenY *= lenY;
    len += lenY * w;
}

void easuTap(
    inout vec3 aC,
    inout float aW,
    vec2 off,
    vec2 dir,
    vec2 len,
    float lob,
    float clp,
    vec3 c) {
    vec2 v;
    v.x = (off.x * dir.x) + (off.y * dir.y);
    v.y = (off.x * (-dir.y)) + (off.y * dir.x);
    v *= len;
    float d2 = min(v.x * v.x + v.y * v.y, clp);

    // 2-lobe Lanczos-like kernel approximation from AMD FSR 1.0.
    float wB = (2.0 / 5.0) * d2 - 1.0;
    float wA = lob * d2 - 1.0;
    wB *= wB;
    wA *= wA;
    wB = (25.0 / 16.0) * wB - (25.0 / 16.0 - 1.0);
    float w = wB * wA;
    aC += c * w;
    aW += w;
}

void main() {
    highp vec2 texSize = vec2(textureSize(uSourceTex, 0));
    highp vec2 pp = vTexCoord * texSize - 0.5;
    highp vec2 fp = floor(pp);
    ivec2 p0 = ivec2(fp);
    vec2 f = vec2(pp - fp);

    // 12-tap cross-plus footprint centered around (f, g, j, k).
    vec4 cb = fetchPx(p0 + ivec2( 0, -1));
    vec4 cc = fetchPx(p0 + ivec2( 1, -1));
    vec4 ce = fetchPx(p0 + ivec2(-1,  0));
    vec4 cf = fetchPx(p0 + ivec2( 0,  0));
    vec4 cg = fetchPx(p0 + ivec2( 1,  0));
    vec4 ch = fetchPx(p0 + ivec2( 2,  0));
    vec4 ci = fetchPx(p0 + ivec2(-1,  1));
    vec4 cj = fetchPx(p0 + ivec2( 0,  1));
    vec4 ck = fetchPx(p0 + ivec2( 1,  1));
    vec4 cl = fetchPx(p0 + ivec2( 2,  1));
    vec4 cn = fetchPx(p0 + ivec2( 0,  2));
    vec4 co = fetchPx(p0 + ivec2( 1,  2));

    float bL = easuLuma(cb.rgb);
    float cL = easuLuma(cc.rgb);
    float eL = easuLuma(ce.rgb);
    float fL = easuLuma(cf.rgb);
    float gL = easuLuma(cg.rgb);
    float hL = easuLuma(ch.rgb);
    float iL = easuLuma(ci.rgb);
    float jL = easuLuma(cj.rgb);
    float kL = easuLuma(ck.rgb);
    float lL = easuLuma(cl.rgb);
    float nL = easuLuma(cn.rgb);
    float oL = easuLuma(co.rgb);

    vec2 dir = vec2(0.0);
    float len = 0.0;
    easuSet(dir, len, f, true,  false, false, false, bL, eL, fL, gL, jL);
    easuSet(dir, len, f, false, true,  false, false, cL, fL, gL, hL, kL);
    easuSet(dir, len, f, false, false, true,  false, fL, iL, jL, kL, nL);
    easuSet(dir, len, f, false, false, false, true,  gL, jL, kL, lL, oL);

    float dirSq = dot(dir, dir);
    if (dirSq < 1e-4) {
        dir = vec2(1.0, 0.0);
    } else {
        dir *= inversesqrt(dirSq);
    }

    len = len * 0.5;
    len = len * len;
    float stretch = (dir.x * dir.x + dir.y * dir.y) /
                    max(abs(dir.x), max(abs(dir.y), 1e-4));
    vec2 len2 = vec2(
        1.0 + (stretch - 1.0) * len,
        1.0 - 0.5 * len);
    float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
    float clp = 1.0 / max(lob, 0.04);

    vec3 min4 = min(min(cf.rgb, cg.rgb), min(cj.rgb, ck.rgb));
    vec3 max4 = max(max(cf.rgb, cg.rgb), max(cj.rgb, ck.rgb));

    vec3 aC = vec3(0.0);
    float aW = 0.0;
    easuTap(aC, aW, vec2( 0.0, -1.0) - f, dir, len2, lob, clp, cb.rgb);
    easuTap(aC, aW, vec2( 1.0, -1.0) - f, dir, len2, lob, clp, cc.rgb);
    easuTap(aC, aW, vec2(-1.0,  0.0) - f, dir, len2, lob, clp, ce.rgb);
    easuTap(aC, aW, vec2( 0.0,  0.0) - f, dir, len2, lob, clp, cf.rgb);
    easuTap(aC, aW, vec2( 1.0,  0.0) - f, dir, len2, lob, clp, cg.rgb);
    easuTap(aC, aW, vec2( 2.0,  0.0) - f, dir, len2, lob, clp, ch.rgb);
    easuTap(aC, aW, vec2(-1.0,  1.0) - f, dir, len2, lob, clp, ci.rgb);
    easuTap(aC, aW, vec2( 0.0,  1.0) - f, dir, len2, lob, clp, cj.rgb);
    easuTap(aC, aW, vec2( 1.0,  1.0) - f, dir, len2, lob, clp, ck.rgb);
    easuTap(aC, aW, vec2( 2.0,  1.0) - f, dir, len2, lob, clp, cl.rgb);
    easuTap(aC, aW, vec2( 0.0,  2.0) - f, dir, len2, lob, clp, cn.rgb);
    easuTap(aC, aW, vec2( 1.0,  2.0) - f, dir, len2, lob, clp, co.rgb);

    vec3 outRgb = clamp(aC / max(aW, 1e-4), min4, max4);
    float outA = mix(mix(cf.a, cg.a, f.x), mix(cj.a, ck.a, f.x), f.y);
    fragColor = vec4(outRgb, outA);
}
)";

// AMD FidelityFX FSR 1.0 Pass 2: RCAS (Robust Contrast-Adaptive Sharpening).
// Uses mediump (FP16) color math and clamps neighbors strictly to the world quad rect.
constexpr char kFsrRcasFsSrc[] = R"(#version 300 es
precision mediump float;
precision highp int;

uniform sampler2D uEasuTex;
uniform ivec2 uClipMinPx;
uniform ivec2 uClipMaxPx;
uniform float uSharpnessScale;

out vec4 fragColor;

vec4 fetchPx(ivec2 p) {
    return texelFetch(uEasuTex, clamp(p, uClipMinPx, uClipMaxPx), 0);
}

// Normalized [0, 1] luma matching hitMax's (1.0 - maxL) / (4.0 * minL - 4.0) bound.
float rcasLuma(vec3 c) {
    return 0.25 * c.r + 0.5 * c.g + 0.25 * c.b;
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 m4 = fetchPx(p);
    vec3 m = m4.rgb;
    vec3 n = fetchPx(p + ivec2( 0,  1)).rgb;
    vec3 s = fetchPx(p + ivec2( 0, -1)).rgb;
    vec3 w = fetchPx(p + ivec2(-1,  0)).rgb;
    vec3 e = fetchPx(p + ivec2( 1,  0)).rgb;

    float mL = rcasLuma(m);
    float nL = rcasLuma(n);
    float sL = rcasLuma(s);
    float wL = rcasLuma(w);
    float eL = rcasLuma(e);

    float mn4 = min(min(nL, sL), min(wL, eL));
    float mx4 = max(max(nL, sL), max(wL, eL));
    if (mx4 <= 1e-4) {
        fragColor = m4;
        return;
    }

    float hitMin = min(mn4, mL) / max(4.0 * mx4, 1e-4);
    float hitMax = (1.0 - max(mx4, mL)) / min(4.0 * mn4 - 4.0, -1e-4);
    float lobeRaw = max(-hitMin, hitMax);
    const float kRcasLimit = 0.25 - (1.0 / 16.0);
    float lobe = max(-kRcasLimit, min(lobeRaw, 0.0)) * uSharpnessScale;

    vec3 outRgb = clamp((lobe * (n + s + w + e) + m) / (4.0 * lobe + 1.0), 0.0, 1.0);
    fragColor = vec4(outRgb, m4.a);
}
)";

// Present shader: composites screen-aligned FSR RCAS output using the game's original
// vertices, color modulation/fade, glTexEnvMode, and glAlphaFunc discard.
constexpr char kFsrPresentVsSrc[] = R"(#version 300 es
in vec4 aPosition;
in vec4 aColor;
uniform mat4 uMVP;
uniform int uUseColorArray;
uniform vec4 uCurrentColor;
out mediump vec4 vColor;
out highp vec4 vClipPos;
void main() {
    vec4 clipPos = uMVP * aPosition;
    gl_Position = clipPos;
    vClipPos = clipPos;
    vColor = (uUseColorArray != 0) ? aColor : uCurrentColor;
}
)";

constexpr char kFsrPresentFsSrc[] = R"(#version 300 es
precision mediump float;
precision highp int;

uniform sampler2D uPostTex;
uniform int uTexEnvMode;
uniform int uUseTexture1;
uniform sampler2D uTexture1;
uniform int uTexEnvMode1;
uniform ivec2 uClipMinPx;
uniform ivec2 uClipMaxPx;
uniform int uAlphaTestEnabled;
uniform int uAlphaFunc;
uniform float uAlphaRef;

in vec4 vColor;
in highp vec4 vClipPos;
out vec4 fragColor;

vec4 applyTexEnv(vec4 prev, vec4 tex, int mode) {
    if (mode == 1) return tex;
    if (mode == 2) return vec4(clamp(prev.rgb + tex.rgb, 0.0, 1.0), prev.a * tex.a);
    if (mode == 3) return vec4(mix(prev.rgb, tex.rgb, tex.a), prev.a);
    return prev * tex;
}

void main() {
    highp vec2 screenUv = (vClipPos.xy / max(vClipPos.w, 1e-5)) * 0.5 + 0.5;
    ivec2 texSize = textureSize(uPostTex, 0);
    ivec2 px = clamp(ivec2(screenUv * vec2(texSize)), uClipMinPx, uClipMaxPx);
    vec4 color = applyTexEnv(vColor, texelFetch(uPostTex, px, 0), uTexEnvMode);
    if (uUseTexture1 != 0) {
        color = applyTexEnv(color, texelFetch(uTexture1, ivec2(0, 0), 0), uTexEnvMode1);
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

GLuint CompilePostShader(GLenum type, const char* source, const char* label) {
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
        OH_LOG_ERROR(LOG_APP, "PostProcess shader '%{public}s' compile failed: %{public}s",
                     label, logBuf);
        ::glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint LinkPostProgram(
    const char* vsSrc,
    const char* fsSrc,
    const char* label,
    const char* attrib0Name,
    const char* attrib1Name = nullptr) {
    const GLuint vs = CompilePostShader(GL_VERTEX_SHADER, vsSrc, label);
    const GLuint fs = CompilePostShader(GL_FRAGMENT_SHADER, fsSrc, label);
    if (vs == 0 || fs == 0) {
        if (vs != 0) ::glDeleteShader(vs);
        if (fs != 0) ::glDeleteShader(fs);
        return 0;
    }
    const GLuint prog = ::glCreateProgram();
    if (prog == 0) {
        ::glDeleteShader(vs);
        ::glDeleteShader(fs);
        return 0;
    }
    ::glAttachShader(prog, vs);
    ::glAttachShader(prog, fs);
    if (attrib0Name != nullptr) {
        ::glBindAttribLocation(prog, 0, attrib0Name);
    }
    if (attrib1Name != nullptr) {
        ::glBindAttribLocation(prog, 1, attrib1Name);
    }
    ::glLinkProgram(prog);
    ::glDeleteShader(vs);
    ::glDeleteShader(fs);

    GLint linked = GL_FALSE;
    ::glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (linked == GL_FALSE) {
        char logBuf[512]{};
        ::glGetProgramInfoLog(prog, sizeof(logBuf), nullptr, logBuf);
        OH_LOG_ERROR(LOG_APP, "PostProcess program '%{public}s' link failed: %{public}s",
                     label, logBuf);
        ::glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

void DrawFullscreenTriangle(GLint posLoc) {
    if (posLoc < 0) {
        return;
    }
    const GLuint loc = static_cast<GLuint>(posLoc);
    ::glEnableVertexAttribArray(loc);
    ::glVertexAttribPointer(loc, 2, GL_FLOAT, GL_FALSE, 0, kFullscreenTriangle);
    ::glDrawArrays(GL_TRIANGLES, 0, 3);
    ::glDisableVertexAttribArray(loc);
}

struct TexelRect {
    GLint minX = 0;
    GLint minY = 0;
    GLint maxX = 0;
    GLint maxY = 0;
};

TexelRect ComputeActiveTexelBounds(
    const WorldLayerDrawInfo& info,
    int32_t srcW,
    int32_t srcH) {
    const int32_t maxW = std::max<int32_t>(0, srcW - 1);
    const int32_t maxH = std::max<int32_t>(0, srcH - 1);
    TexelRect rect;
    rect.minX = std::clamp(
        static_cast<int32_t>(std::floor(info.uvMinX * static_cast<float>(srcW))), 0, maxW);
    rect.minY = std::clamp(
        static_cast<int32_t>(std::floor(info.uvMinY * static_cast<float>(srcH))), 0, maxH);
    rect.maxX = std::clamp(
        static_cast<int32_t>(std::ceil(info.uvMaxX * static_cast<float>(srcW))) - 1, rect.minX, maxW);
    rect.maxY = std::clamp(
        static_cast<int32_t>(std::ceil(info.uvMaxY * static_cast<float>(srcH))) - 1, rect.minY, maxH);
    return rect;
}

} // namespace

ScopedPostProcessGlState::ScopedPostProcessGlState() {
    ::glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    ::glGetIntegerv(GL_VIEWPORT, prevViewport);
    ::glGetIntegerv(GL_SCISSOR_BOX, prevScissor);
    prevScissorTest = ::glIsEnabled(GL_SCISSOR_TEST);
    prevBlend = ::glIsEnabled(GL_BLEND);
    prevDepthTest = ::glIsEnabled(GL_DEPTH_TEST);
    prevStencilTest = ::glIsEnabled(GL_STENCIL_TEST);
    prevCullFace = ::glIsEnabled(GL_CULL_FACE);
    ::glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActiveTexture);
    ::glActiveTexture(GL_TEXTURE0);
    ::glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex0Binding);
}

ScopedPostProcessGlState::~ScopedPostProcessGlState() {
    ::glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
    ::glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
    ::glScissor(prevScissor[0], prevScissor[1], prevScissor[2], prevScissor[3]);
    if (prevScissorTest) ::glEnable(GL_SCISSOR_TEST); else ::glDisable(GL_SCISSOR_TEST);
    if (prevBlend) ::glEnable(GL_BLEND); else ::glDisable(GL_BLEND);
    if (prevDepthTest) ::glEnable(GL_DEPTH_TEST); else ::glDisable(GL_DEPTH_TEST);
    if (prevStencilTest) ::glEnable(GL_STENCIL_TEST); else ::glDisable(GL_STENCIL_TEST);
    if (prevCullFace) ::glEnable(GL_CULL_FACE); else ::glDisable(GL_CULL_FACE);
    ::glActiveTexture(GL_TEXTURE0);
    ::glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex0Binding));
    ::glActiveTexture(static_cast<GLenum>(prevActiveTexture));
}

bool GlesPostProcessor::Initialize() {
    DestroyResources();
    ::glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTextureSize_);

    // 1. MMPX program
    mmpxProg_.program = LinkPostProgram(kFullscreenVsSrc, kMmpxFsSrc, "MMPX", "aPosition");
    if (mmpxProg_.program == 0) {
        DestroyResources();
        return false;
    }
    mmpxProg_.aPosition = ::glGetAttribLocation(mmpxProg_.program, "aPosition");
    mmpxProg_.uSourceTex = ::glGetUniformLocation(mmpxProg_.program, "uSourceTex");
    mmpxProg_.uSrcMinTexel = ::glGetUniformLocation(mmpxProg_.program, "uSrcMinTexel");
    mmpxProg_.uSrcMaxTexel = ::glGetUniformLocation(mmpxProg_.program, "uSrcMaxTexel");

    // 2. FSR EASU program
    fsrEasuProg_.program = LinkPostProgram(
        kFsrEasuVsSrc, kFsrEasuFsSrc, "FSR_EASU", "aPosition", "aTexCoord");
    if (fsrEasuProg_.program == 0) {
        DestroyResources();
        return false;
    }
    fsrEasuProg_.aPosition = ::glGetAttribLocation(fsrEasuProg_.program, "aPosition");
    fsrEasuProg_.aTexCoord = ::glGetAttribLocation(fsrEasuProg_.program, "aTexCoord");
    fsrEasuProg_.uMVP = ::glGetUniformLocation(fsrEasuProg_.program, "uMVP");
    fsrEasuProg_.uTexMatrix = ::glGetUniformLocation(fsrEasuProg_.program, "uTexMatrix");
    fsrEasuProg_.uSourceTex = ::glGetUniformLocation(fsrEasuProg_.program, "uSourceTex");
    fsrEasuProg_.uSrcMinTexel = ::glGetUniformLocation(fsrEasuProg_.program, "uSrcMinTexel");
    fsrEasuProg_.uSrcMaxTexel = ::glGetUniformLocation(fsrEasuProg_.program, "uSrcMaxTexel");

    // 3. FSR RCAS program
    fsrRcasProg_.program = LinkPostProgram(kFullscreenVsSrc, kFsrRcasFsSrc, "FSR_RCAS", "aPosition");
    if (fsrRcasProg_.program == 0) {
        DestroyResources();
        return false;
    }
    fsrRcasProg_.aPosition = ::glGetAttribLocation(fsrRcasProg_.program, "aPosition");
    fsrRcasProg_.uEasuTex = ::glGetUniformLocation(fsrRcasProg_.program, "uEasuTex");
    fsrRcasProg_.uClipMinPx = ::glGetUniformLocation(fsrRcasProg_.program, "uClipMinPx");
    fsrRcasProg_.uClipMaxPx = ::glGetUniformLocation(fsrRcasProg_.program, "uClipMaxPx");
    fsrRcasProg_.uSharpnessScale = ::glGetUniformLocation(fsrRcasProg_.program, "uSharpnessScale");

    // 4. FSR Present program
    fsrPresentProg_.program = LinkPostProgram(
        kFsrPresentVsSrc, kFsrPresentFsSrc, "FSR_Present", "aPosition", "aColor");
    if (fsrPresentProg_.program == 0) {
        DestroyResources();
        return false;
    }
    fsrPresentProg_.aPosition = ::glGetAttribLocation(fsrPresentProg_.program, "aPosition");
    fsrPresentProg_.aColor = ::glGetAttribLocation(fsrPresentProg_.program, "aColor");
    fsrPresentProg_.uMVP = ::glGetUniformLocation(fsrPresentProg_.program, "uMVP");
    fsrPresentProg_.uUseColorArray = ::glGetUniformLocation(fsrPresentProg_.program, "uUseColorArray");
    fsrPresentProg_.uCurrentColor = ::glGetUniformLocation(fsrPresentProg_.program, "uCurrentColor");
    fsrPresentProg_.uPostTex = ::glGetUniformLocation(fsrPresentProg_.program, "uPostTex");
    fsrPresentProg_.uTexEnvMode = ::glGetUniformLocation(fsrPresentProg_.program, "uTexEnvMode");
    fsrPresentProg_.uUseTexture1 = ::glGetUniformLocation(fsrPresentProg_.program, "uUseTexture1");
    fsrPresentProg_.uTexture1 = ::glGetUniformLocation(fsrPresentProg_.program, "uTexture1");
    fsrPresentProg_.uTexEnvMode1 = ::glGetUniformLocation(fsrPresentProg_.program, "uTexEnvMode1");
    fsrPresentProg_.uClipMinPx = ::glGetUniformLocation(fsrPresentProg_.program, "uClipMinPx");
    fsrPresentProg_.uClipMaxPx = ::glGetUniformLocation(fsrPresentProg_.program, "uClipMaxPx");
    fsrPresentProg_.uAlphaTestEnabled = ::glGetUniformLocation(fsrPresentProg_.program, "uAlphaTestEnabled");
    fsrPresentProg_.uAlphaFunc = ::glGetUniformLocation(fsrPresentProg_.program, "uAlphaFunc");
    fsrPresentProg_.uAlphaRef = ::glGetUniformLocation(fsrPresentProg_.program, "uAlphaRef");

    initialized_ = true;
    OH_LOG_INFO(LOG_APP,
                "ES 3.0 post-processing initialized (maxTexSize=%{public}d, mmpxProg=%{public}u, easuProg=%{public}u, rcasProg=%{public}u, presentProg=%{public}u)",
                maxTextureSize_, mmpxProg_.program, fsrEasuProg_.program,
                fsrRcasProg_.program, fsrPresentProg_.program);
    return true;
}

void GlesPostProcessor::DeleteFbo(FboTarget* target) {
    if (target == nullptr) {
        return;
    }
    if (target->fbo != 0) {
        ::glDeleteFramebuffers(1, &target->fbo);
        target->fbo = 0;
    }
    if (target->texture != 0) {
        ::glDeleteTextures(1, &target->texture);
        target->texture = 0;
    }
    target->size = FboDimensions{};
}

void GlesPostProcessor::DestroyResources() {
    DeleteFbo(&mmpxFbo_);
    DeleteFbo(&fsrEasuFbo_);
    DeleteFbo(&fsrRcasFbo_);
    if (mmpxProg_.program != 0) ::glDeleteProgram(mmpxProg_.program);
    if (fsrEasuProg_.program != 0) ::glDeleteProgram(fsrEasuProg_.program);
    if (fsrRcasProg_.program != 0) ::glDeleteProgram(fsrRcasProg_.program);
    if (fsrPresentProg_.program != 0) ::glDeleteProgram(fsrPresentProg_.program);
    ResetHandles();
}

void GlesPostProcessor::ResetHandles() {
    initialized_ = false;
    maxTextureSize_ = 0;
    mmpxProg_ = MmpxProgram{};
    fsrEasuProg_ = FsrEasuProgram{};
    fsrRcasProg_ = FsrRcasProgram{};
    fsrPresentProg_ = FsrPresentProgramHandles{};
    mmpxFbo_ = FboTarget{};
    fsrEasuFbo_ = FboTarget{};
    fsrRcasFbo_ = FboTarget{};
}

void GlesPostProcessor::TrimInactiveFbos(TextureFilterMode activeMode) {
    if (activeMode != TextureFilterMode::kMmpx && mmpxFbo_.fbo != 0) {
        DeleteFbo(&mmpxFbo_);
    }
    if (activeMode != TextureFilterMode::kFsr &&
        (fsrEasuFbo_.fbo != 0 || fsrRcasFbo_.fbo != 0)) {
        DeleteFbo(&fsrEasuFbo_);
        DeleteFbo(&fsrRcasFbo_);
    }
}

bool GlesPostProcessor::EnsureFbo(FboTarget* target, const FboDimensions& desired) {
    if (target == nullptr || !desired.IsValid()) {
        return false;
    }
    if (!NeedsFboRebuild(target->size, desired) &&
        target->fbo != 0 &&
        target->texture != 0 &&
        ::glIsFramebuffer(target->fbo) == GL_TRUE &&
        ::glIsTexture(target->texture) == GL_TRUE) {
        return true;
    }

    DeleteFbo(target);

    GLint prevFbo = 0;
    GLint prevActiveTex = GL_TEXTURE0;
    GLint prevTexBinding = 0;
    ::glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    ::glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActiveTex);
    ::glActiveTexture(GL_TEXTURE0);
    ::glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTexBinding);

    GLuint tex = 0;
    ::glGenTextures(1, &tex);
    ::glBindTexture(GL_TEXTURE_2D, tex);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    ::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    ::glTexImage2D(
        GL_TEXTURE_2D, 0, GL_RGBA8, desired.width, desired.height, 0,
        GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

    GLuint fbo = 0;
    ::glGenFramebuffers(1, &fbo);
    ::glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    ::glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);

    const GLenum status = ::glCheckFramebufferStatus(GL_FRAMEBUFFER);
    ::glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
    ::glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTexBinding));
    ::glActiveTexture(static_cast<GLenum>(prevActiveTex));

    if (status != GL_FRAMEBUFFER_COMPLETE) {
        OH_LOG_ERROR(LOG_APP,
                     "PostProcess FBO incomplete (%{public}dx%{public}d, status=0x%{public}x)",
                     desired.width, desired.height, status);
        if (fbo != 0) ::glDeleteFramebuffers(1, &fbo);
        if (tex != 0) ::glDeleteTextures(1, &tex);
        return false;
    }

    target->fbo = fbo;
    target->texture = tex;
    target->size = desired;
    OH_LOG_INFO(LOG_APP, "Allocated post-process FBO %{public}dx%{public}d (fbo=%{public}u tex=%{public}u)",
                desired.width, desired.height, fbo, tex);
    return true;
}

GLuint GlesPostProcessor::RunMmpxPass(
    GLuint sourceTexture,
    int32_t srcTexWidth,
    int32_t srcTexHeight,
    const WorldLayerDrawInfo& worldInfo) {
    if (!initialized_ || sourceTexture == 0) {
        return 0;
    }
    const FboDimensions desired = ComputeMmpxFboSize(srcTexWidth, srcTexHeight, maxTextureSize_);
    if (!desired.IsValid()) {
        return 0;
    }
    if (!EnsureFbo(&mmpxFbo_, desired)) {
        return 0;
    }

    const TexelRect bounds = ComputeActiveTexelBounds(worldInfo, srcTexWidth, srcTexHeight);

    ScopedPostProcessGlState guard;
    ::glBindFramebuffer(GL_FRAMEBUFFER, mmpxFbo_.fbo);
    ::glViewport(0, 0, desired.width, desired.height);
    ::glDisable(GL_BLEND);
    ::glDisable(GL_DEPTH_TEST);
    ::glDisable(GL_STENCIL_TEST);
    ::glDisable(GL_CULL_FACE);

    // Restrict MMPX shading to the active 2x sub-region so unused padding texels are skipped.
    ::glEnable(GL_SCISSOR_TEST);
    ::glScissor(
        bounds.minX * 2,
        bounds.minY * 2,
        (bounds.maxX - bounds.minX + 1) * 2,
        (bounds.maxY - bounds.minY + 1) * 2);

    ::glUseProgram(mmpxProg_.program);
    ::glActiveTexture(GL_TEXTURE0);
    ::glBindTexture(GL_TEXTURE_2D, sourceTexture);
    if (mmpxProg_.uSourceTex >= 0) ::glUniform1i(mmpxProg_.uSourceTex, 0);
    if (mmpxProg_.uSrcMinTexel >= 0) ::glUniform2i(mmpxProg_.uSrcMinTexel, bounds.minX, bounds.minY);
    if (mmpxProg_.uSrcMaxTexel >= 0) ::glUniform2i(mmpxProg_.uSrcMaxTexel, bounds.maxX, bounds.maxY);

    DrawFullscreenTriangle(mmpxProg_.aPosition);
    return mmpxFbo_.texture;
}

void GlesPostProcessor::BeginFsrEasuPass(
    GLuint sourceTexture,
    const DrawStateSnapshot& snap,
    const WorldLayerDrawInfo& worldInfo) {
    const TexelRect bounds = ComputeActiveTexelBounds(
        worldInfo, snap.textureMeta.width, snap.textureMeta.height);

    ::glBindFramebuffer(GL_FRAMEBUFFER, fsrEasuFbo_.fbo);
    ::glViewport(0, 0, fsrEasuFbo_.size.width, fsrEasuFbo_.size.height);
    ::glUseProgram(fsrEasuProg_.program);
    ::glActiveTexture(GL_TEXTURE0);
    ::glBindTexture(GL_TEXTURE_2D, sourceTexture);
    if (fsrEasuProg_.uMVP >= 0) ::glUniformMatrix4fv(fsrEasuProg_.uMVP, 1, GL_FALSE, snap.mvp.m.data());
    if (fsrEasuProg_.uTexMatrix >= 0) ::glUniformMatrix4fv(fsrEasuProg_.uTexMatrix, 1, GL_FALSE, snap.texMatrix.m.data());
    if (fsrEasuProg_.uSourceTex >= 0) ::glUniform1i(fsrEasuProg_.uSourceTex, 0);
    if (fsrEasuProg_.uSrcMinTexel >= 0) ::glUniform2i(fsrEasuProg_.uSrcMinTexel, bounds.minX, bounds.minY);
    if (fsrEasuProg_.uSrcMaxTexel >= 0) ::glUniform2i(fsrEasuProg_.uSrcMaxTexel, bounds.maxX, bounds.maxY);
}

GLuint GlesPostProcessor::FinishFsrRcasPass(const WorldLayerDrawInfo& worldInfo) {
    const float sharpnessScale = std::exp2(-kFsrRcasSharpnessStops);

    ::glBindFramebuffer(GL_FRAMEBUFFER, fsrRcasFbo_.fbo);
    ::glViewport(0, 0, fsrRcasFbo_.size.width, fsrRcasFbo_.size.height);
    ::glEnable(GL_SCISSOR_TEST);
    ::glScissor(
        worldInfo.clipMinX,
        worldInfo.clipMinY,
        std::max<int32_t>(1, worldInfo.clipMaxX - worldInfo.clipMinX + 1),
        std::max<int32_t>(1, worldInfo.clipMaxY - worldInfo.clipMinY + 1));

    ::glUseProgram(fsrRcasProg_.program);
    ::glActiveTexture(GL_TEXTURE0);
    ::glBindTexture(GL_TEXTURE_2D, fsrEasuFbo_.texture);
    if (fsrRcasProg_.uEasuTex >= 0) ::glUniform1i(fsrRcasProg_.uEasuTex, 0);
    if (fsrRcasProg_.uClipMinPx >= 0) ::glUniform2i(fsrRcasProg_.uClipMinPx, worldInfo.clipMinX, worldInfo.clipMinY);
    if (fsrRcasProg_.uClipMaxPx >= 0) ::glUniform2i(fsrRcasProg_.uClipMaxPx, worldInfo.clipMaxX, worldInfo.clipMaxY);
    if (fsrRcasProg_.uSharpnessScale >= 0) ::glUniform1f(fsrRcasProg_.uSharpnessScale, sharpnessScale);

    DrawFullscreenTriangle(fsrRcasProg_.aPosition);
    return fsrRcasFbo_.texture;
}

void GlesPostProcessor::ApplyFsrPresentUniforms(
    const DrawStateSnapshot& snap,
    const WorldLayerDrawInfo& worldInfo,
    GLuint postTexture,
    int32_t encodedTexEnvMode,
    int32_t encodedTexEnvMode1,
    int32_t encodedAlphaFunc) {
    ::glUseProgram(fsrPresentProg_.program);
    ::glActiveTexture(GL_TEXTURE0);
    ::glBindTexture(GL_TEXTURE_2D, postTexture);
    if (fsrPresentProg_.uMVP >= 0) ::glUniformMatrix4fv(fsrPresentProg_.uMVP, 1, GL_FALSE, snap.mvp.m.data());
    if (fsrPresentProg_.uUseColorArray >= 0) ::glUniform1i(fsrPresentProg_.uUseColorArray, snap.useColorArray ? 1 : 0);
    if (fsrPresentProg_.uCurrentColor >= 0) ::glUniform4fv(fsrPresentProg_.uCurrentColor, 1, snap.currentColor.data());
    if (fsrPresentProg_.uPostTex >= 0) ::glUniform1i(fsrPresentProg_.uPostTex, 0);
    if (fsrPresentProg_.uTexEnvMode >= 0) ::glUniform1i(fsrPresentProg_.uTexEnvMode, encodedTexEnvMode);
    if (fsrPresentProg_.uUseTexture1 >= 0) ::glUniform1i(fsrPresentProg_.uUseTexture1, snap.useTexture1 ? 1 : 0);
    if (fsrPresentProg_.uTexture1 >= 0) ::glUniform1i(fsrPresentProg_.uTexture1, 1);
    if (fsrPresentProg_.uTexEnvMode1 >= 0) ::glUniform1i(fsrPresentProg_.uTexEnvMode1, encodedTexEnvMode1);
    if (fsrPresentProg_.uClipMinPx >= 0) ::glUniform2i(fsrPresentProg_.uClipMinPx, worldInfo.clipMinX, worldInfo.clipMinY);
    if (fsrPresentProg_.uClipMaxPx >= 0) ::glUniform2i(fsrPresentProg_.uClipMaxPx, worldInfo.clipMaxX, worldInfo.clipMaxY);
    if (fsrPresentProg_.uAlphaTestEnabled >= 0) ::glUniform1i(fsrPresentProg_.uAlphaTestEnabled, snap.alphaTestEnabled ? 1 : 0);
    if (fsrPresentProg_.uAlphaFunc >= 0) ::glUniform1i(fsrPresentProg_.uAlphaFunc, encodedAlphaFunc);
    if (fsrPresentProg_.uAlphaRef >= 0) ::glUniform1f(fsrPresentProg_.uAlphaRef, snap.alphaRef);
}

} // namespace inotia4::bridge::gles_shim
