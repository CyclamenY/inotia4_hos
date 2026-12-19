#ifndef INOTIA4_BRIDGE_GLES_SHIM_GLES_POST_PROCESS_H_
#define INOTIA4_BRIDGE_GLES_SHIM_GLES_POST_PROCESS_H_

#include <GLES3/gl3.h>

#include <cstdint>

#include "bridge/gles_shim/gles_state_machine.h"

namespace inotia4::bridge::gles_shim {

// Manages OpenGL ES 3.0 offscreen FBO post-processing passes (2x MMPX and
// AMD FSR 1.0 EASU+RCAS) for dynamic world software-framebuffer layers.
//
// Quick mental model for C++ devs new to OpenGL ES 3.0:
//   - FBO (Framebuffer Object): an offscreen render target backed by a texture
//     instead of the screen. Rendering into an FBO lets us run multi-pass GPU
//     image filters before compositing to the final display.
//   - texelFetch(): reads an exact integer texel coordinate (x, y) bypassing
//     bilinear filtering and GL_TEXTURE_WRAP modes, preventing border bleed.
//   - EASU (Edge-Adaptive Spatial Upsampling): FSR 1.0 pass 1 — detects local
//     edge orientation from a 12-tap neighborhood and resamples anisotropically.
//   - RCAS (Robust Contrast-Adaptive Sharpening): FSR 1.0 pass 2 — 5-tap cross
//     sharpening pass that restores edge crispness without ringing/halos.
class GlesPostProcessor {
public:
    GlesPostProcessor() = default;
    ~GlesPostProcessor() = default;

    GlesPostProcessor(const GlesPostProcessor&) = delete;
    GlesPostProcessor& operator=(const GlesPostProcessor&) = delete;

    // Compiles/links the ES 3.0 MMPX, FSR EASU, FSR RCAS, and Present programs.
    // Must be called on the render thread with an active ES 3.0 EGLContext.
    bool Initialize();

    // Deletes all GL programs, FBOs, and textures while the EGLContext is active.
    void DestroyResources();

    // Zeroes cached GL handles without calling glDelete* (context already lost/destroyed).
    void ResetHandles();

    // Releases FBO textures not needed by `activeMode` to reduce VRAM usage.
    void TrimInactiveFbos(TextureFilterMode activeMode);

    // Executes the 2x MMPX offscreen pass into an FBO sized (2*texW x 2*texH).
    // Returns the output GL texture handle (0 on failure / safe fallback).
    // Preserves caller's FBO, viewport, scissor, blend, depth, stencil, cull, and active texture.
    GLuint RunMmpxPass(
        GLuint sourceTexture,
        int32_t srcTexWidth,
        int32_t srcTexHeight,
        const WorldLayerDrawInfo& worldInfo);

    // Executes the AMD FSR 1.0 EASU + RCAS offscreen passes into FBOs matching the viewport size.
    // Returns the final RCAS output GL texture handle (0 on failure / safe fallback).
    // `drawEasuFn` is invoked with the EASU shader program bound and active to draw the world quad.
    template <typename DrawFn>
    GLuint RunFsrPass(
        GLuint sourceTexture,
        const DrawStateSnapshot& snap,
        const WorldLayerDrawInfo& worldInfo,
        DrawFn&& drawEasuFn);

    // Exposes compiled attribute locations for Present composite pass.
    GLint FsrPresentPosLoc() const { return fsrPresentProg_.aPosition; }
    GLint FsrPresentColorLoc() const { return fsrPresentProg_.aColor; }

    void ApplyFsrPresentUniforms(
        const DrawStateSnapshot& snap,
        const WorldLayerDrawInfo& worldInfo,
        GLuint postTexture,
        int32_t encodedTexEnvMode,
        int32_t encodedTexEnvMode1,
        int32_t encodedAlphaFunc);

    bool IsReady() const { return initialized_; }

private:
    struct FboTarget {
        GLuint fbo = 0;
        GLuint texture = 0;
        FboDimensions size{};
    };

    struct MmpxProgram {
        GLuint program = 0;
        GLint aPosition = -1;
        GLint uSourceTex = -1;
        GLint uSrcMinTexel = -1;
        GLint uSrcMaxTexel = -1;
    };

    struct FsrEasuProgram {
        GLuint program = 0;
        GLint aPosition = -1;
        GLint aTexCoord = -1;
        GLint uMVP = -1;
        GLint uTexMatrix = -1;
        GLint uSourceTex = -1;
        GLint uSrcMinTexel = -1;
        GLint uSrcMaxTexel = -1;
    };

    struct FsrRcasProgram {
        GLuint program = 0;
        GLint aPosition = -1;
        GLint uEasuTex = -1;
        GLint uClipMinPx = -1;
        GLint uClipMaxPx = -1;
        GLint uSharpnessScale = -1;
    };

    struct FsrPresentProgramHandles {
        GLuint program = 0;
        GLint aPosition = -1;
        GLint aColor = -1;
        GLint uMVP = -1;
        GLint uUseColorArray = -1;
        GLint uCurrentColor = -1;
        GLint uPostTex = -1;
        GLint uTexEnvMode = -1;
        GLint uUseTexture1 = -1;
        GLint uTexture1 = -1;
        GLint uTexEnvMode1 = -1;
        GLint uClipMinPx = -1;
        GLint uClipMaxPx = -1;
        GLint uAlphaTestEnabled = -1;
        GLint uAlphaFunc = -1;
        GLint uAlphaRef = -1;
    };

    bool EnsureFbo(FboTarget* target, const FboDimensions& desired);
    void DeleteFbo(FboTarget* target);
    void BeginFsrEasuPass(
        GLuint sourceTexture,
        const DrawStateSnapshot& snap,
        const WorldLayerDrawInfo& worldInfo);
    GLuint FinishFsrRcasPass(const WorldLayerDrawInfo& worldInfo);

    bool initialized_ = false;
    GLint maxTextureSize_ = 0;

    MmpxProgram mmpxProg_{};
    FsrEasuProgram fsrEasuProg_{};
    FsrRcasProgram fsrRcasProg_{};
    FsrPresentProgramHandles fsrPresentProg_{};

    FboTarget mmpxFbo_{};
    FboTarget fsrEasuFbo_{};
    FboTarget fsrRcasFbo_{};
};

// Header helper for scoped GL state preservation across offscreen FBO passes.
struct ScopedPostProcessGlState {
    GLint prevFbo = 0;
    GLint prevViewport[4]{};
    GLint prevScissor[4]{};
    GLboolean prevScissorTest = GL_FALSE;
    GLboolean prevBlend = GL_FALSE;
    GLboolean prevDepthTest = GL_FALSE;
    GLboolean prevStencilTest = GL_FALSE;
    GLboolean prevCullFace = GL_FALSE;
    GLint prevActiveTexture = GL_TEXTURE0;
    GLint prevTex0Binding = 0;

    ScopedPostProcessGlState();
    ~ScopedPostProcessGlState();
};

template <typename DrawFn>
GLuint GlesPostProcessor::RunFsrPass(
    GLuint sourceTexture,
    const DrawStateSnapshot& snap,
    const WorldLayerDrawInfo& worldInfo,
    DrawFn&& drawEasuFn) {
    if (!initialized_ || sourceTexture == 0) {
        return 0;
    }
    const FboDimensions desired = ComputeFsrFboSize(
        snap.viewport[2], snap.viewport[3], maxTextureSize_);
    if (!desired.IsValid()) {
        return 0;
    }
    if (!EnsureFbo(&fsrEasuFbo_, desired)) {
        return 0;
    }
    if (!EnsureFbo(&fsrRcasFbo_, desired)) {
        DeleteFbo(&fsrEasuFbo_);
        return 0;
    }

    ScopedPostProcessGlState guard;
    ::glDisable(GL_BLEND);
    ::glDisable(GL_DEPTH_TEST);
    ::glDisable(GL_STENCIL_TEST);
    ::glDisable(GL_CULL_FACE);
    ::glDisable(GL_SCISSOR_TEST);

    BeginFsrEasuPass(sourceTexture, snap, worldInfo);
    drawEasuFn(fsrEasuProg_.aPosition, fsrEasuProg_.aTexCoord);

    return FinishFsrRcasPass(worldInfo);
}

} // namespace inotia4::bridge::gles_shim

#endif // INOTIA4_BRIDGE_GLES_SHIM_GLES_POST_PROCESS_H_
