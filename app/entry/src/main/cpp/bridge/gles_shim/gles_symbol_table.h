#ifndef INOTIA4_BRIDGE_GLES_SHIM_GLES_SYMBOL_TABLE_H_
#define INOTIA4_BRIDGE_GLES_SHIM_GLES_SYMBOL_TABLE_H_

#include <array>
#include <cstddef>
#include <string_view>

namespace inotia4::bridge::gles_shim {

constexpr size_t kExpectedGlesImportCount = 58;

// Exact list of all 58 gl* imports declared by libgame.so (docs/gl_imports.md).
inline const std::array<std::string_view, kExpectedGlesImportCount>& ExpectedGlesImports() {
    static constexpr std::array<std::string_view, kExpectedGlesImportCount> kSymbols = {
        "glActiveTexture",
        "glAlphaFunc",
        "glBindTexture",
        "glBlendFunc",
        "glClear",
        "glClearColor",
        "glClearColorx",
        "glClientActiveTexture",
        "glColor4x",
        "glColorPointer",
        "glCompressedTexImage2D",
        "glCopyTexImage2D",
        "glCopyTexSubImage2D",
        "glDeleteTextures",
        "glDepthMask",
        "glDisable",
        "glDisableClientState",
        "glDrawArrays",
        "glDrawElements",
        "glEnable",
        "glEnableClientState",
        "glFinish",
        "glFrustumx",
        "glGenTextures",
        "glGetError",
        "glGetFixedv",
        "glGetIntegerv",
        "glGetPointerv",
        "glIsEnabled",
        "glLightxv",
        "glLineWidthx",
        "glLoadIdentity",
        "glLoadMatrixf",
        "glLoadMatrixx",
        "glMatrixMode",
        "glMultMatrixx",
        "glNormalPointer",
        "glOrthox",
        "glPointSizex",
        "glPopMatrix",
        "glPushMatrix",
        "glRotatex",
        "glScalex",
        "glScissor",
        "glShadeModel",
        "glStencilMask",
        "glTexCoordPointer",
        "glTexEnvf",
        "glTexEnvx",
        "glTexEnvxv",
        "glTexImage2D",
        "glTexParameterf",
        "glTexParameteri",
        "glTexParameterx",
        "glTexSubImage2D",
        "glTranslatex",
        "glVertexPointer",
        "glViewport",
    };
    return kSymbols;
}

} // namespace inotia4::bridge::gles_shim

#endif // INOTIA4_BRIDGE_GLES_SHIM_GLES_SYMBOL_TABLE_H_
