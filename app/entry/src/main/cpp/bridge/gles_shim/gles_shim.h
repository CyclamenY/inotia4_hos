#ifndef INOTIA4_BRIDGE_GLES_SHIM_GLES_SHIM_H_
#define INOTIA4_BRIDGE_GLES_SHIM_GLES_SHIM_H_

#include <cstdint>

#include "bridge/gles_shim/gles_state_machine.h"
#include "bridge/loader/symbol_router.h"

namespace inotia4::bridge::gles_shim {

// Registers all 58 GLES 1.1 -> GLES 2.0/3.0 entrypoints into `router`.
// Includes glGetPointerv explicitly so libgame.so never binds to libGLESv3.so's
// GLES 3.2 debug symbol of the same name.
void RegisterGlesShimSymbols(loader::SymbolRouter& router);

// Pre-compiles and links the shader program(s) under the active EGL context.
// Uses #version 300 es + MMPX/FSR post-processing when glesMajorVersion >= 3,
// otherwise falls back cleanly to #version 100 + Sharp-Bilinear.
bool InitializeGlesShim(int32_t glesMajorVersion = 2);

// Explicitly deletes cached GL shader/program/FBO/texture handles while the
// EGLContext is still current to prevent VRAM/handle leaks on teardown.
void DestroyGlesShimResources();

// Invalidates cached GL shader/program/FBO/texture handles when the EGLContext
// is already destroyed or unbound.
void ResetGlesShimContext();

// Returns the active GLES major version configured for the shim (3, 2, or 0 if uninitialized).
int32_t GetActiveGlesMajorVersion();

// Tracks whether any GL draw/clear occurred on the current frame so EglRenderer
// only swaps buffers when content actually changed.
void MarkFrameDirty();
bool ConsumeFrameDirty();

// Runtime texture filter mode selection (GL_LINEAR / Sharp-Bilinear / MMPX / FSR 1.0).
// Under ES 2.0 fallback, MMPX and FSR 1.0 resolve to Sharp-Bilinear.
void SetTextureFilterMode(TextureFilterMode mode);
TextureFilterMode GetTextureFilterMode();
TextureFilterMode GetEffectiveTextureFilterMode();

// Runtime static-atlas 5-tap CAS sharpening strength in [0.0, 1.0].
// Effective when ES 3.0 FSR 1.0 mode samples static GL_RGBA atlases.
void SetStaticAtlasSharpness(float sharpness);
float GetStaticAtlasSharpness();

// Backwards-compatible wrappers mapped onto TextureFilterMode.
void SetSharpBilinearEnabled(bool enabled);
bool IsSharpBilinearEnabled();

// Draws a small colored + checkerboard-textured test quad using the GLES 1.1
// shim pipeline (matrix stack, GL_FIXED vertex/texcoord arrays, shader, alpha test).
void DrawShimTestPrimitive(int32_t viewportWidth, int32_t viewportHeight);

} // namespace inotia4::bridge::gles_shim

#endif // INOTIA4_BRIDGE_GLES_SHIM_GLES_SHIM_H_
