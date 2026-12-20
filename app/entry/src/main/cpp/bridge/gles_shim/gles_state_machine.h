#ifndef INOTIA4_BRIDGE_GLES_SHIM_GLES_STATE_MACHINE_H_
#define INOTIA4_BRIDGE_GLES_SHIM_GLES_STATE_MACHINE_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "bridge/gles_shim/gles_enums.h"
#include "core/fixed_point.h"

namespace inotia4::bridge::gles_shim {

constexpr size_t kMaxMatrixStackDepth = 32;
constexpr size_t kMaxTextureUnits = 2;

enum class CapRouting {
    kShimOnly,
    kPassThrough,
    kUnsupported,
};

// Classifies a glEnable/glDisable capability enum so GLES 1.1 fixed-function
// caps (GL_TEXTURE_2D, GL_ALPHA_TEST, GL_LIGHTING, ...) are never forwarded
// to GLES 2.0, where they would raise GL_INVALID_ENUM.
CapRouting ClassifyCapability(uint32_t cap);

struct VertexArrayDesc {
    bool enabled = false;
    int32_t size = 4;
    uint32_t type = gl_const::kFloat;
    int32_t stride = 0;
    const void* pointer = nullptr;
};

struct TextureMetadata {
    int32_t width = 0;
    int32_t height = 0;
    // Active uploaded content bounds within POT texture (defaults to width/height
    // on TexImage2D; refined on initial origin TexSubImage2D so shaders never
    // read uninitialized POT padding).
    int32_t contentWidth = 0;
    int32_t contentHeight = 0;
    uint32_t format = 0;
    uint32_t subImageUpdateCount = 0;
};

struct TextureScale {
    float x = 1.0f;
    float y = 1.0f;
};

struct DrawStateSnapshot {
    std::array<int32_t, 4> viewport{};
    core::Mat4 mvp = core::Mat4::Identity();
    core::Mat4 texMatrix = core::Mat4::Identity();
    core::Mat4 texMatrix1 = core::Mat4::Identity();
    bool useTexture = false;
    bool textureIsAlpha = false;
    uint32_t boundTexture = 0;
    uint32_t texEnvMode = gl_const::kModulate;
    TextureMetadata textureMeta{};
    bool useTexture1 = false;
    bool texture1IsAlpha = false;
    uint32_t boundTexture1 = 0;
    uint32_t texEnvMode1 = gl_const::kModulate;
    TextureMetadata texture1Meta{};
    bool useColorArray = false;
    std::array<float, 4> currentColor{1.0f, 1.0f, 1.0f, 1.0f};
    bool alphaTestEnabled = false;
    uint32_t alphaFunc = gl_const::kAlways;
    float alphaRef = 0.0f;
    float pointSize = 1.0f;
    VertexArrayDesc vertexArray{};
    VertexArrayDesc colorArray{};
    VertexArrayDesc texCoordArray{};
    VertexArrayDesc texCoordArray1{};
};

// Estimates per-axis magnification ratio (screen pixels per object unit, adjusted
// by texMatrix axis scale) when draw geometry is unavailable or degenerate.
// Assumes 1 object unit ~= 1 texel (as in pixel-space glOrthox 2D rendering);
// texWidth/texHeight act as > 0 validity guards since MVP alone cannot determine
// the UV span of an arbitrary quad. Returns {1, 1} on invalid/degenerate inputs.
TextureScale ComputeTextureScaleFromMatrix(
    const std::array<int32_t, 4>& viewport,
    const core::Mat4& mvp,
    const core::Mat4& texMatrix,
    int32_t texWidth,
    int32_t texHeight);

// Computes exact per-axis magnification ratio (screen pixels per texel) for the
// given texture unit (0 or 1) from the draw call's vertex/texcoord geometry via
// the 2D screen-to-texel Jacobian of the first non-degenerate triangle. Falls
// back to ComputeTextureScaleFromMatrix when geometry is absent or degenerate.
TextureScale ComputeDrawTextureScale(
    const DrawStateSnapshot& snap,
    size_t unit,
    uint32_t drawMode,
    size_t vertexStart,
    size_t vertexCount,
    const void* indices = nullptr,
    uint32_t indexType = 0,
    int32_t indexCount = 0);

// Clamps per-axis scale for Sharp-Bilinear: axes with scale <= 1.0 (minification
// or 1:1) clamp to 1.0 so the shader degrades cleanly to ordinary GL_LINEAR.
inline constexpr TextureScale ClampSharpBilinearScale(TextureScale scale) {
    return TextureScale{
        scale.x > 1.0f ? scale.x : 1.0f,
        scale.y > 1.0f ? scale.y : 1.0f,
    };
}

// Runtime texture filtering / post-processing modes.
enum class TextureFilterMode : int32_t {
    kLinear = 0,        // Raw GL_LINEAR sampling
    kSharpBilinear = 1, // Sharp-Bilinear magnification shader (#2)
    kMmpx = 2,          // 2x MMPX offscreen FBO post-process (ES 3.0 only)
    kFsr = 3,           // AMD FSR 1.0 (EASU + RCAS) offscreen FBO (ES 3.0 only)
};

bool IsValidTextureFilterMode(int32_t rawMode);
TextureFilterMode ClampTextureFilterMode(int32_t rawMode);
TextureFilterMode ResolveEffectiveFilterMode(TextureFilterMode requested, int32_t glesMajorVersion);
const char* TextureFilterModeName(TextureFilterMode mode);

// Per-texture fragment shader sampling path selected at draw time.
enum class TextureSamplePath : int32_t {
    kLinear = 0,              // Raw GL_LINEAR (GL_ALPHA fonts, GL_LINEAR mode, 1x1 tint, <=1x)
    kSharpBilinear = 1,       // Sharp-Bilinear magnification shader
    kStaticAtlasAdaptive = 2, // ES 3.0 FSR mode: alpha-safe Catmull-Rom + mild CAS for static RGBA
};

// Default static-atlas 5-tap CAS sharpness in [0.0, 1.0].
constexpr float kDefaultStaticAtlasSharpness = 0.25f;

// Clamps static-atlas CAS sharpness to [0.0, 1.0] (non-finite values revert to default).
float ClampStaticAtlasSharpness(float raw);

// Selects the shader sampling path for a texture unit.
// Strictly preserves GL_ALPHA vector fonts on raw GL_LINEAR, 1x1 tint textures
// and minified/1:1 draws on raw GL_LINEAR, and routes only magnified static
// GL_RGBA atlases (subImageUpdateCount <= 1) to kStaticAtlasAdaptive under ES 3.0
// FSR 1.0 mode.
TextureSamplePath ResolveTextureSamplePath(
    TextureFilterMode effectiveMode,
    int32_t glesMajorVersion,
    bool isAlpha,
    const TextureMetadata& meta,
    TextureScale scale);

// Offscreen FBO dimensions and dynamic rebuild helpers (zero GL dependencies).
struct FboDimensions {
    int32_t width = 0;
    int32_t height = 0;

    bool IsValid() const { return width > 0 && height > 0; }
    bool operator==(const FboDimensions& other) const {
        return width == other.width && height == other.height;
    }
    bool operator!=(const FboDimensions& other) const {
        return !(*this == other);
    }
};

// Computes 2x MMPX FBO dimensions from source texture size.
// Returns {0, 0} on non-positive sizes, int32 overflow, or exceeding maxTextureSize (> 0).
FboDimensions ComputeMmpxFboSize(
    int32_t srcTexWidth,
    int32_t srcTexHeight,
    int32_t maxTextureSize = 0);

// Computes FSR 1.0 FBO dimensions following current viewport size.
// Returns {0, 0} on non-positive sizes or exceeding maxTextureSize (> 0).
FboDimensions ComputeFsrFboSize(
    int32_t viewportWidth,
    int32_t viewportHeight,
    int32_t maxTextureSize = 0);

// Returns true when `desired` is valid and differs from `current`.
bool NeedsFboRebuild(const FboDimensions& current, const FboDimensions& desired);

// Behavioral classification thresholds for world software-framebuffer layer detection.
// Intentionally free of any fixed resolution, aspect ratio, or 512x512/480x320 assumptions.
constexpr uint32_t kWorldLayerMinSubImageUpdates = 4;
constexpr float kWorldLayerMinMajorCoverage = 0.80f;
constexpr float kWorldLayerMinMinorCoverage = 0.45f;
constexpr float kWorldLayerMinAreaCoverage = 0.45f;

struct WorldLayerDrawInfo {
    bool isWorldLayer = false;
    float coverWidth = 0.0f;
    float coverHeight = 0.0f;
    float coverArea = 0.0f;
    // Active drawn UV bounds (after texture matrix transform).
    float uvMinX = 0.0f;
    float uvMinY = 0.0f;
    float uvMaxX = 0.0f;
    float uvMaxY = 0.0f;
    // Screen-pixel bounding box in OpenGL bottom-up viewport coordinates [0, vpW-1] x [0, vpH-1].
    int32_t clipMinX = 0;
    int32_t clipMinY = 0;
    int32_t clipMaxX = 0;
    int32_t clipMaxY = 0;
};

// Classifies whether a draw call represents a magnified, dynamically updated,
// non-GL_ALPHA world software-framebuffer layer that covers most of the viewport.
// GL_ALPHA font textures, static UI atlases, multi-textured draws, minified draws,
// thin strips, and small dynamic widgets/minimaps are excluded.
WorldLayerDrawInfo EvaluateWorldLayerDraw(
    const DrawStateSnapshot& snap,
    uint32_t drawMode,
    size_t vertexStart,
    size_t vertexCount,
    const void* indices = nullptr,
    uint32_t indexType = 0,
    int32_t indexCount = 0,
    uint32_t minSubImageUpdates = kWorldLayerMinSubImageUpdates);

// Converts `count` vertex attributes of `size` GLfixed (16.16) components
// (respecting byte `stride`, or tightly packed when `stride == 0`) to floats.
void ConvertFixedAttributesToFloat(
    const void* src,
    int32_t size,
    int32_t stride,
    size_t count,
    std::vector<float>* out);

// Returns the maximum index referenced by an element index array, or 0 if invalid.
size_t MaxElementIndex(const void* indices, uint32_t indexType, int32_t count);

// Pure C++ CPU-side state machine emulating OpenGL ES 1.1 fixed-function state.
// Has zero HarmonyOS NDK or OpenGL header dependencies so it runs in host gtest.
class GlesStateMachine {
public:
    GlesStateMachine();

    // Matrix stack & transforms (GLES 1.1 fixed-point + float)
    void MatrixMode(uint32_t mode);
    void LoadIdentity();
    void LoadMatrixf(const float* m);
    void LoadMatrixx(const int32_t* m);
    void MultMatrixx(const int32_t* m);
    bool PushMatrix();
    bool PopMatrix();
    void Orthox(int32_t left, int32_t right, int32_t bottom, int32_t top, int32_t zNear, int32_t zFar);
    void Frustumx(int32_t left, int32_t right, int32_t bottom, int32_t top, int32_t zNear, int32_t zFar);
    void Translatex(int32_t x, int32_t y, int32_t z);
    void Rotatex(int32_t angle, int32_t x, int32_t y, int32_t z);
    void Scalex(int32_t x, int32_t y, int32_t z);

    core::Mat4 ComputeMvp() const;
    const core::Mat4& TextureMatrix() const;

    // Capability filtering & state queries
    CapRouting SetCapability(uint32_t cap, bool enabled);
    bool IsEnabled(uint32_t cap, bool* outHandledLocally) const;
    bool GetIntegerv(uint32_t pname, int32_t* params) const;
    bool GetFixedv(uint32_t pname, int32_t* params) const;

    // Client state & vertex attribute pointers
    void EnableClientState(uint32_t array);
    void DisableClientState(uint32_t array);
    void ClientActiveTexture(uint32_t texture);
    void VertexPointer(int32_t size, uint32_t type, int32_t stride, const void* pointer);
    void ColorPointer(int32_t size, uint32_t type, int32_t stride, const void* pointer);
    void TexCoordPointer(int32_t size, uint32_t type, int32_t stride, const void* pointer);
    void NormalPointer(uint32_t type, int32_t stride, const void* pointer);
    bool GetPointerv(uint32_t pname, void** params) const;

    // Texture units, viewport, color, texture env, alpha test & fixed-function misc
    void ActiveTexture(uint32_t texture);
    void BindTexture(uint32_t target, uint32_t texture);
    void TexImage2D(
        uint32_t target,
        int32_t level,
        int32_t internalFormat,
        int32_t width,
        int32_t height,
        uint32_t format);
    void TexSubImage2D(uint32_t target, int32_t level);
    void TexSubImage2D(
        uint32_t target,
        int32_t level,
        int32_t xoffset,
        int32_t yoffset,
        int32_t width,
        int32_t height);
    TextureMetadata ActiveTextureMetadata(uint32_t target) const;
    void DeleteTextures(size_t count, const uint32_t* textures);
    void Viewport(int32_t x, int32_t y, int32_t width, int32_t height);
    void Scissor(
        int32_t x,
        int32_t y,
        int32_t width,
        int32_t height,
        int32_t* outClampedWidth = nullptr,
        int32_t* outClampedHeight = nullptr);
    void BlendFunc(uint32_t sfactor, uint32_t dfactor);
    void Color4x(int32_t r, int32_t g, int32_t b, int32_t a);
    void TexEnvf(uint32_t target, uint32_t pname, float param);
    void TexEnvx(uint32_t target, uint32_t pname, int32_t param);
    void TexEnvxv(uint32_t target, uint32_t pname, const int32_t* params);
    void AlphaFunc(uint32_t func, float ref);
    void PointSizex(int32_t size);
    float LineWidthx(int32_t width);
    void ShadeModel(uint32_t mode);
    void Lightxv(uint32_t light, uint32_t pname, const int32_t* params);

    DrawStateSnapshot BuildDrawState() const;

private:
    core::MatrixStack& ActiveStack();
    const core::MatrixStack& ActiveStack() const;
    VertexArrayDesc* FindClientArrayMutable(uint32_t capOrPointerPname);
    const VertexArrayDesc* FindClientArray(uint32_t capOrPointerPname) const;
    bool IsShimCapEnabled(uint32_t cap) const;

    uint32_t matrixMode_ = gl_const::kModelview;
    core::MatrixStack modelviewStack_;
    core::MatrixStack projectionStack_;
    std::array<core::MatrixStack, kMaxTextureUnits> textureStacks_;

    std::unordered_map<uint32_t, bool> shimCaps_;

    uint32_t activeTextureUnit_ = 0;
    uint32_t clientActiveTextureUnit_ = 0;
    std::array<bool, kMaxTextureUnits> texture2DEnabled_{};
    std::array<uint32_t, kMaxTextureUnits> boundTextures_{};
    std::unordered_map<uint32_t, TextureMetadata> textureMetadata_;
    std::array<int32_t, 4> viewport_{};
    std::array<int32_t, 4> scissorBox_{};
    bool scissorInitialized_ = false;
    uint32_t blendSrc_ = gl_const::kOne;
    uint32_t blendDst_ = gl_const::kZero;

    VertexArrayDesc vertexArray_{};
    VertexArrayDesc colorArray_{};
    VertexArrayDesc normalArray_{};
    std::array<VertexArrayDesc, kMaxTextureUnits> texCoordArrays_{};

    std::array<float, 4> currentColor_{1.0f, 1.0f, 1.0f, 1.0f};
    std::array<uint32_t, kMaxTextureUnits> texEnvMode_{gl_const::kModulate, gl_const::kModulate};
    std::array<std::array<float, 4>, kMaxTextureUnits> texEnvColor_{};

    uint32_t alphaFunc_ = gl_const::kAlways;
    float alphaRef_ = 0.0f;
    float pointSize_ = 1.0f;
    float lineWidth_ = 1.0f;
    uint32_t shadeModel_ = gl_const::kSmooth;
};

} // namespace inotia4::bridge::gles_shim

#endif // INOTIA4_BRIDGE_GLES_SHIM_GLES_STATE_MACHINE_H_
