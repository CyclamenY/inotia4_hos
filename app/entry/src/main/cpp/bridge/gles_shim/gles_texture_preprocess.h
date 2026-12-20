#ifndef INOTIA4_BRIDGE_GLES_SHIM_GLES_TEXTURE_PREPROCESS_H_
#define INOTIA4_BRIDGE_GLES_SHIM_GLES_TEXTURE_PREPROCESS_H_

#include <cstddef>
#include <cstdint>

namespace inotia4::bridge::gles_shim {

// Upper bound per axis for one-time CPU static-atlas edge dilation so upload
// latency and temporary buffer memory stay tightly bounded on mobile devices.
constexpr int32_t kMaxPreprocessTextureSize = 2048;

// Number of 8-neighbor dilation rings propagated into fully transparent pixels
// (alpha == 0). 2 rings cover both bilinear footprints and 4x4 bicubic taps
// bordering an opaque/semi-transparent silhouette without crossing wide gutters.
constexpr int32_t kDefaultEdgeDilationIterations = 2;

// Returns true when a glTexImage2D / glTexSubImage2D upload represents an
// initial static GL_RGBA + GL_UNSIGNED_BYTE atlas suitable for one-time alpha
// edge color dilation. Strictly excludes GL_ALPHA fonts, GL_RGB/RGB565 world
// framebuffers, 1x1 uniform tint textures, partial dirty rects, repeated
// dynamic updates, and oversized allocations.
bool ShouldDilateStaticRgbaUpload(
    uint32_t target,
    int32_t level,
    int32_t xoffset,
    int32_t yoffset,
    int32_t width,
    int32_t height,
    uint32_t format,
    uint32_t type,
    const void* pixels,
    uint32_t priorSubImageUpdateCount,
    int32_t maxTextureSize = kMaxPreprocessTextureSize);

// Quick scan returning true if `rgba[0..w*h*4)` contains at least one fully
// transparent pixel (a == 0) adjacent (8-neighborhood) to a visible pixel (a > 0).
// Allows callers to skip allocating a temporary copy when dilation is a no-op
// (e.g. fully opaque or fully transparent atlases).
bool HasDilatableTransparentEdge(
    const uint8_t* rgba,
    int32_t width,
    int32_t height);

// Propagates RGB colors from visible pixels (alpha > 0) into adjacent fully
// transparent pixels (alpha == 0) for `iterations` breadth-first rings using
// spatial (cardinal=2, diagonal=1) * alpha weighted averaging.
// Alpha bytes and pixels with alpha > 0 are NEVER modified.
// Returns the number of transparent pixels updated.
size_t DilateRgbaTransparentEdges(
    uint8_t* rgba,
    int32_t width,
    int32_t height,
    int32_t iterations = kDefaultEdgeDilationIterations);

} // namespace inotia4::bridge::gles_shim

#endif // INOTIA4_BRIDGE_GLES_SHIM_GLES_TEXTURE_PREPROCESS_H_
