#ifndef INOTIA4_BRIDGE_GLES_SHIM_GLES_SHIM_H_
#define INOTIA4_BRIDGE_GLES_SHIM_GLES_SHIM_H_

#include <cstdint>

#include "bridge/loader/symbol_router.h"

namespace inotia4::bridge::gles_shim {

// Registers all 58 GLES 1.1 -> GLES 2.0 entrypoints into `router`.
// Includes glGetPointerv explicitly so libgame.so never binds to libGLESv3.so's
// GLES 3.2 debug symbol of the same name.
void RegisterGlesShimSymbols(loader::SymbolRouter& router);

// Pre-compiles and links the GLES 1.1 -> 2.0 shader program under the active EGL context.
bool InitializeGlesShim();

// Invalidates cached GL shader/program/texture handles when the EGLContext is destroyed.
void ResetGlesShimContext();

// Tracks whether any GL draw/clear occurred on the current frame so EglRenderer
// only swaps buffers when content actually changed.
void MarkFrameDirty();
bool ConsumeFrameDirty();

// Toggles Sharp-Bilinear magnification filtering for non-GL_ALPHA textures.
// Enabled by default; disable to fall back to raw GL_LINEAR for A/B debugging.
void SetSharpBilinearEnabled(bool enabled);
bool IsSharpBilinearEnabled();

// Draws a small colored + checkerboard-textured test quad using the GLES 1.1
// shim pipeline (matrix stack, GL_FIXED vertex/texcoord arrays, shader, alpha test).
void DrawShimTestPrimitive(int32_t viewportWidth, int32_t viewportHeight);

} // namespace inotia4::bridge::gles_shim

#endif // INOTIA4_BRIDGE_GLES_SHIM_GLES_SHIM_H_
