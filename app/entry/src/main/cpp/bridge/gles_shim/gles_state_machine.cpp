#include "bridge/gles_shim/gles_state_machine.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace inotia4::bridge::gles_shim {
namespace {

constexpr float kEpsilon = 1e-6f;
constexpr size_t kMaxJacobianTriangles = 8;

bool IsClientArrayCap(uint32_t cap) {
    return cap == gl_const::kVertexArray ||
           cap == gl_const::kNormalArray ||
           cap == gl_const::kColorArray ||
           cap == gl_const::kTextureCoordArray;
}

size_t ComponentByteSize(uint32_t type) {
    switch (type) {
        case gl_const::kByte:
        case gl_const::kUnsignedByte:
            return 1;
        case gl_const::kShort:
        case gl_const::kUnsignedShort:
            return 2;
        case gl_const::kFloat:
        case gl_const::kFixed:
            return 4;
        default:
            return 0;
    }
}

bool ReadComponentAsFloat(const uint8_t* ptr, uint32_t type, float* out) {
    switch (type) {
        case gl_const::kFloat: {
            float v = 0.0f;
            std::memcpy(&v, ptr, sizeof(v));
            *out = v;
            return true;
        }
        case gl_const::kFixed: {
            int32_t v = 0;
            std::memcpy(&v, ptr, sizeof(v));
            *out = core::FixedToFloat(v);
            return true;
        }
        case gl_const::kShort: {
            int16_t v = 0;
            std::memcpy(&v, ptr, sizeof(v));
            *out = static_cast<float>(v);
            return true;
        }
        case gl_const::kUnsignedShort: {
            uint16_t v = 0;
            std::memcpy(&v, ptr, sizeof(v));
            *out = static_cast<float>(v);
            return true;
        }
        case gl_const::kByte: {
            int8_t v = 0;
            std::memcpy(&v, ptr, sizeof(v));
            *out = static_cast<float>(v);
            return true;
        }
        case gl_const::kUnsignedByte: {
            uint8_t v = 0;
            std::memcpy(&v, ptr, sizeof(v));
            *out = static_cast<float>(v);
            return true;
        }
        default:
            return false;
    }
}

bool ReadVertexVec4(
    const VertexArrayDesc& arr,
    size_t vertexIndex,
    float defaultZ,
    float defaultW,
    std::array<float, 4>* out) {
    if (!arr.enabled || arr.pointer == nullptr || arr.size <= 0 || arr.size > 4) {
        return false;
    }
    const size_t compSize = ComponentByteSize(arr.type);
    if (compSize == 0) {
        return false;
    }
    const size_t byteStride = (arr.stride > 0)
        ? static_cast<size_t>(arr.stride)
        : static_cast<size_t>(arr.size) * compSize;
    const uint8_t* elem = static_cast<const uint8_t*>(arr.pointer) + vertexIndex * byteStride;
    (*out) = {0.0f, 0.0f, defaultZ, defaultW};
    for (int32_t c = 0; c < arr.size; ++c) {
        if (!ReadComponentAsFloat(elem + static_cast<size_t>(c) * compSize, arr.type, &(*out)[c])) {
            return false;
        }
    }
    return true;
}

std::array<float, 4> TransformVec4(const core::Mat4& mat, const std::array<float, 4>& v) {
    std::array<float, 4> out{};
    for (size_t row = 0; row < 4; ++row) {
        out[row] = mat.At(row, 0) * v[0] +
                   mat.At(row, 1) * v[1] +
                   mat.At(row, 2) * v[2] +
                   mat.At(row, 3) * v[3];
    }
    return out;
}

bool IsValidIndexType(uint32_t indexType) {
    return indexType == gl_const::kUnsignedByte ||
           indexType == gl_const::kUnsignedShort ||
           indexType == gl_const::kUnsignedInt;
}

size_t ReadElementIndex(const void* indices, uint32_t indexType, size_t pos) {
    if (indexType == gl_const::kUnsignedByte) {
        return static_cast<const uint8_t*>(indices)[pos];
    }
    if (indexType == gl_const::kUnsignedShort) {
        uint16_t idx = 0;
        std::memcpy(&idx, static_cast<const uint8_t*>(indices) + pos * sizeof(idx), sizeof(idx));
        return idx;
    }
    uint32_t idx = 0;
    std::memcpy(&idx, static_cast<const uint8_t*>(indices) + pos * sizeof(idx), sizeof(idx));
    return idx;
}

bool MapVertexToScreenAndTexel(
    const core::Mat4& mvp,
    const core::Mat4& texMatrix,
    const std::array<int32_t, 4>& viewport,
    int32_t texWidth,
    int32_t texHeight,
    const VertexArrayDesc& posArr,
    const VertexArrayDesc& uvArr,
    size_t vertexIndex,
    std::array<float, 2>* outScreen,
    std::array<float, 2>* outTexel) {
    std::array<float, 4> pos{};
    std::array<float, 4> uv{};
    if (!ReadVertexVec4(posArr, vertexIndex, 0.0f, 1.0f, &pos) ||
        !ReadVertexVec4(uvArr, vertexIndex, 0.0f, 1.0f, &uv)) {
        return false;
    }
    const auto clip = TransformVec4(mvp, pos);
    if (!std::isfinite(clip[3]) || std::fabs(clip[3]) <= kEpsilon) {
        return false;
    }
    const float invW = 1.0f / clip[3];
    const float sx = 0.5f * static_cast<float>(viewport[2]) * clip[0] * invW;
    const float sy = 0.5f * static_cast<float>(viewport[3]) * clip[1] * invW;

    // Match kVertexShaderSrc exactly: vTexCoord = (uTexMatrix * vec4(aTexCoord, 0.0, 1.0)).xy
    const auto tUv = TransformVec4(texMatrix, uv);
    const float tx = tUv[0] * static_cast<float>(texWidth);
    const float ty = tUv[1] * static_cast<float>(texHeight);
    if (!std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(tx) || !std::isfinite(ty)) {
        return false;
    }
    *outScreen = {sx, sy};
    *outTexel = {tx, ty};
    return true;
}

} // namespace

TextureScale ComputeTextureScaleFromMatrix(
    const std::array<int32_t, 4>& viewport,
    const core::Mat4& mvp,
    const core::Mat4& texMatrix,
    int32_t texWidth,
    int32_t texHeight) {
    if (viewport[2] <= 0 || viewport[3] <= 0 || texWidth <= 0 || texHeight <= 0) {
        return TextureScale{};
    }
    const float halfW = 0.5f * static_cast<float>(viewport[2]);
    const float halfH = 0.5f * static_cast<float>(viewport[3]);

    float sx = std::hypot(halfW * mvp.At(0, 0), halfH * mvp.At(1, 0));
    float sy = std::hypot(halfW * mvp.At(0, 1), halfH * mvp.At(1, 1));

    const float texAxisX = std::hypot(texMatrix.At(0, 0), texMatrix.At(1, 0));
    const float texAxisY = std::hypot(texMatrix.At(0, 1), texMatrix.At(1, 1));
    if (texAxisX > kEpsilon) {
        sx /= texAxisX;
    }
    if (texAxisY > kEpsilon) {
        sy /= texAxisY;
    }

    if (!std::isfinite(sx) || sx <= 0.0f) {
        sx = 1.0f;
    }
    if (!std::isfinite(sy) || sy <= 0.0f) {
        sy = 1.0f;
    }
    return TextureScale{sx, sy};
}

TextureScale ComputeDrawTextureScale(
    const DrawStateSnapshot& snap,
    size_t unit,
    uint32_t drawMode,
    size_t vertexStart,
    size_t vertexCount,
    const void* indices,
    uint32_t indexType,
    int32_t indexCount) {
    const TextureMetadata& meta = (unit == 1) ? snap.texture1Meta : snap.textureMeta;
    const core::Mat4& texMatrix = (unit == 1) ? snap.texMatrix1 : snap.texMatrix;
    const VertexArrayDesc& uvArr = (unit == 1) ? snap.texCoordArray1 : snap.texCoordArray;

    if (snap.viewport[2] <= 0 || snap.viewport[3] <= 0 || meta.width <= 0 || meta.height <= 0) {
        return TextureScale{};
    }

    const bool useIndices = (indices != nullptr && indexCount > 0 && IsValidIndexType(indexType));
    if (indices != nullptr && indexCount > 0 && !useIndices) {
        return ComputeTextureScaleFromMatrix(
            snap.viewport, snap.mvp, texMatrix, meta.width, meta.height);
    }
    const size_t primVertCount = useIndices ? static_cast<size_t>(indexCount) : vertexCount;
    size_t triCount = 0;
    if (primVertCount >= 3) {
        if (drawMode == gl_const::kTriangles) {
            triCount = primVertCount / 3;
        } else if (drawMode == gl_const::kTriangleStrip || drawMode == gl_const::kTriangleFan) {
            triCount = primVertCount - 2;
        }
    }

    const size_t maxTris = std::min(triCount, kMaxJacobianTriangles);
    for (size_t t = 0; t < maxTris; ++t) {
        size_t p0 = 0;
        size_t p1 = 0;
        size_t p2 = 0;
        if (drawMode == gl_const::kTriangles) {
            p0 = t * 3;
            p1 = t * 3 + 1;
            p2 = t * 3 + 2;
        } else if (drawMode == gl_const::kTriangleStrip) {
            p0 = t;
            p1 = t + 1;
            p2 = t + 2;
        } else {
            p0 = 0;
            p1 = t + 1;
            p2 = t + 2;
        }

        const size_t v0 = useIndices
            ? ReadElementIndex(indices, indexType, p0)
            : (vertexStart + p0);
        const size_t v1 = useIndices
            ? ReadElementIndex(indices, indexType, p1)
            : (vertexStart + p1);
        const size_t v2 = useIndices
            ? ReadElementIndex(indices, indexType, p2)
            : (vertexStart + p2);

        if (useIndices && (v0 >= vertexCount || v1 >= vertexCount || v2 >= vertexCount)) {
            continue;
        }

        std::array<float, 2> s0{}, s1{}, s2{};
        std::array<float, 2> t0{}, t1{}, t2{};
        if (!MapVertexToScreenAndTexel(
                snap.mvp, texMatrix, snap.viewport, meta.width, meta.height,
                snap.vertexArray, uvArr, v0, &s0, &t0) ||
            !MapVertexToScreenAndTexel(
                snap.mvp, texMatrix, snap.viewport, meta.width, meta.height,
                snap.vertexArray, uvArr, v1, &s1, &t1) ||
            !MapVertexToScreenAndTexel(
                snap.mvp, texMatrix, snap.viewport, meta.width, meta.height,
                snap.vertexArray, uvArr, v2, &s2, &t2)) {
            continue;
        }

        const float ds1x = s1[0] - s0[0];
        const float ds1y = s1[1] - s0[1];
        const float ds2x = s2[0] - s0[0];
        const float ds2y = s2[1] - s0[1];

        const float dt1x = t1[0] - t0[0];
        const float dt1y = t1[1] - t0[1];
        const float dt2x = t2[0] - t0[0];
        const float dt2y = t2[1] - t0[1];

        const float det = dt1x * dt2y - dt2x * dt1y;
        if (!std::isfinite(det) || std::fabs(det) <= kEpsilon) {
            continue;
        }
        const float invDet = 1.0f / det;
        const float dSduX = (dt2y * ds1x - dt1y * ds2x) * invDet;
        const float dSduY = (dt2y * ds1y - dt1y * ds2y) * invDet;
        const float dSdvX = (-dt2x * ds1x + dt1x * ds2x) * invDet;
        const float dSdvY = (-dt2x * ds1y + dt1x * ds2y) * invDet;

        const float sx = std::hypot(dSduX, dSduY);
        const float sy = std::hypot(dSdvX, dSdvY);
        if (std::isfinite(sx) && std::isfinite(sy) && sx > 0.0f && sy > 0.0f) {
            return TextureScale{sx, sy};
        }
    }

    return ComputeTextureScaleFromMatrix(
        snap.viewport, snap.mvp, texMatrix, meta.width, meta.height);
}

bool IsValidTextureFilterMode(int32_t rawMode) {
    return rawMode >= static_cast<int32_t>(TextureFilterMode::kLinear) &&
           rawMode <= static_cast<int32_t>(TextureFilterMode::kFsr);
}

TextureFilterMode ClampTextureFilterMode(int32_t rawMode) {
    if (IsValidTextureFilterMode(rawMode)) {
        return static_cast<TextureFilterMode>(rawMode);
    }
    return TextureFilterMode::kSharpBilinear;
}

TextureFilterMode ResolveEffectiveFilterMode(TextureFilterMode requested, int32_t glesMajorVersion) {
    if (glesMajorVersion < 3 &&
        (requested == TextureFilterMode::kMmpx || requested == TextureFilterMode::kFsr)) {
        return TextureFilterMode::kSharpBilinear;
    }
    return requested;
}

const char* TextureFilterModeName(TextureFilterMode mode) {
    switch (mode) {
        case TextureFilterMode::kLinear: return "GL_LINEAR";
        case TextureFilterMode::kSharpBilinear: return "Sharp-Bilinear";
        case TextureFilterMode::kMmpx: return "MMPX";
        case TextureFilterMode::kFsr: return "FSR 1.0";
        default: return "Unknown";
    }
}

float ClampStaticAtlasSharpness(float raw) {
    if (!std::isfinite(raw)) {
        return kDefaultStaticAtlasSharpness;
    }
    return std::clamp(raw, 0.0f, 1.0f);
}

TextureSamplePath ResolveTextureSamplePath(
    TextureFilterMode effectiveMode,
    int32_t glesMajorVersion,
    bool isAlpha,
    const TextureMetadata& meta,
    TextureScale scale) {
    if (isAlpha || meta.format == gl_const::kAlpha) {
        return TextureSamplePath::kLinear;
    }
    if (effectiveMode == TextureFilterMode::kLinear) {
        return TextureSamplePath::kLinear;
    }
    const int32_t effW = (meta.contentWidth > 0) ? meta.contentWidth : meta.width;
    const int32_t effH = (meta.contentHeight > 0) ? meta.contentHeight : meta.height;
    if (effW <= 1 || effH <= 1) {
        return TextureSamplePath::kLinear;
    }
    if (scale.x <= 1.0f && scale.y <= 1.0f) {
        return TextureSamplePath::kLinear;
    }
    if (glesMajorVersion >= 3 &&
        effectiveMode == TextureFilterMode::kFsr &&
        meta.format == gl_const::kRgba &&
        meta.subImageUpdateCount <= 1 &&
        scale.x > 1.0f && scale.y > 1.0f) {
        return TextureSamplePath::kStaticAtlasAdaptive;
    }
    return TextureSamplePath::kSharpBilinear;
}

FboDimensions ComputeMmpxFboSize(
    int32_t srcTexWidth,
    int32_t srcTexHeight,
    int32_t maxTextureSize) {
    if (srcTexWidth <= 0 || srcTexHeight <= 0) {
        return FboDimensions{};
    }
    const int64_t outW = static_cast<int64_t>(srcTexWidth) * 2;
    const int64_t outH = static_cast<int64_t>(srcTexHeight) * 2;
    if (outW > std::numeric_limits<int32_t>::max() ||
        outH > std::numeric_limits<int32_t>::max()) {
        return FboDimensions{};
    }
    if (maxTextureSize > 0 && (outW > maxTextureSize || outH > maxTextureSize)) {
        return FboDimensions{};
    }
    return FboDimensions{static_cast<int32_t>(outW), static_cast<int32_t>(outH)};
}

FboDimensions ComputeFsrFboSize(
    int32_t viewportWidth,
    int32_t viewportHeight,
    int32_t maxTextureSize) {
    if (viewportWidth <= 0 || viewportHeight <= 0) {
        return FboDimensions{};
    }
    if (maxTextureSize > 0 &&
        (viewportWidth > maxTextureSize || viewportHeight > maxTextureSize)) {
        return FboDimensions{};
    }
    return FboDimensions{viewportWidth, viewportHeight};
}

bool NeedsFboRebuild(const FboDimensions& current, const FboDimensions& desired) {
    return desired.IsValid() && current != desired;
}

WorldLayerDrawInfo EvaluateWorldLayerDraw(
    const DrawStateSnapshot& snap,
    uint32_t drawMode,
    size_t vertexStart,
    size_t vertexCount,
    const void* indices,
    uint32_t indexType,
    int32_t indexCount,
    uint32_t minSubImageUpdates) {
    WorldLayerDrawInfo info;

    // Must be a non-GL_ALPHA unit-0 draw with valid metadata and viewport.
    // A secondary unit-1 texture is only allowed when it is a uniform 1x1 non-alpha
    // color-tint/dummy texture (preserved during the final composite pass); real
    // multi-texture lightmaps/masks (size > 1x1 or GL_ALPHA) are excluded.
    if (!snap.useTexture || snap.textureIsAlpha) {
        return info;
    }
    if (snap.useTexture1) {
        const bool isUniformTintUnit1 =
            !snap.texture1IsAlpha &&
            snap.texture1Meta.format != gl_const::kAlpha &&
            snap.texture1Meta.width == 1 &&
            snap.texture1Meta.height == 1;
        if (!isUniformTintUnit1) {
            return info;
        }
    }
    const TextureMetadata& meta = snap.textureMeta;
    if (meta.format == gl_const::kAlpha || meta.width <= 0 || meta.height <= 0) {
        return info;
    }
    if (meta.subImageUpdateCount < minSubImageUpdates) {
        return info;
    }
    const int32_t vpW = snap.viewport[2];
    const int32_t vpH = snap.viewport[3];
    if (vpW <= 0 || vpH <= 0) {
        return info;
    }
    if (!snap.vertexArray.enabled || snap.vertexArray.pointer == nullptr ||
        !snap.texCoordArray.enabled || snap.texCoordArray.pointer == nullptr) {
        return info;
    }

    // World software framebuffer blits are single-quad primitives (3..6 vertices/indices).
    if (drawMode != gl_const::kTriangles &&
        drawMode != gl_const::kTriangleStrip &&
        drawMode != gl_const::kTriangleFan) {
        return info;
    }
    const bool useIndices = (indices != nullptr && indexCount > 0);
    const size_t primVertCount = useIndices ? static_cast<size_t>(indexCount) : vertexCount;
    if (primVertCount < 3 || primVertCount > 6) {
        return info;
    }

    float minNdcX = std::numeric_limits<float>::infinity();
    float maxNdcX = -std::numeric_limits<float>::infinity();
    float minNdcY = std::numeric_limits<float>::infinity();
    float maxNdcY = -std::numeric_limits<float>::infinity();
    float minU = std::numeric_limits<float>::infinity();
    float maxU = -std::numeric_limits<float>::infinity();
    float minV = std::numeric_limits<float>::infinity();
    float maxV = -std::numeric_limits<float>::infinity();

    for (size_t i = 0; i < primVertCount; ++i) {
        const size_t vIdx = useIndices
            ? ReadElementIndex(indices, indexType, i)
            : (vertexStart + i);
        if (useIndices && vIdx >= vertexCount) {
            return info;
        }
        std::array<float, 4> pos{};
        std::array<float, 4> uv{};
        if (!ReadVertexVec4(snap.vertexArray, vIdx, 0.0f, 1.0f, &pos) ||
            !ReadVertexVec4(snap.texCoordArray, vIdx, 0.0f, 1.0f, &uv)) {
            return info;
        }
        const auto clip = TransformVec4(snap.mvp, pos);
        if (!std::isfinite(clip[3]) || clip[3] <= kEpsilon) {
            return info;
        }
        const float invW = 1.0f / clip[3];
        const float ndcX = clip[0] * invW;
        const float ndcY = clip[1] * invW;
        const auto tUv = TransformVec4(snap.texMatrix, uv);
        float u = tUv[0];
        float v = tUv[1];
        if (std::fabs(tUv[3]) > kEpsilon && tUv[3] != 1.0f) {
            u /= tUv[3];
            v /= tUv[3];
        }
        if (!std::isfinite(ndcX) || !std::isfinite(ndcY) ||
            !std::isfinite(u) || !std::isfinite(v)) {
            return info;
        }
        minNdcX = std::min(minNdcX, ndcX);
        maxNdcX = std::max(maxNdcX, ndcX);
        minNdcY = std::min(minNdcY, ndcY);
        maxNdcY = std::max(maxNdcY, ndcY);
        minU = std::min(minU, u);
        maxU = std::max(maxU, u);
        minV = std::min(minV, v);
        maxV = std::max(maxV, v);
    }

    if (!(maxU > minU && maxV > minV)) {
        return info;
    }

    const float clampedMinX = std::clamp(minNdcX, -1.0f, 1.0f);
    const float clampedMaxX = std::clamp(maxNdcX, -1.0f, 1.0f);
    const float clampedMinY = std::clamp(minNdcY, -1.0f, 1.0f);
    const float clampedMaxY = std::clamp(maxNdcY, -1.0f, 1.0f);

    const float coverW = std::max(0.0f, (clampedMaxX - clampedMinX) * 0.5f);
    const float coverH = std::max(0.0f, (clampedMaxY - clampedMinY) * 0.5f);
    const float coverArea = coverW * coverH;

    info.coverWidth = coverW;
    info.coverHeight = coverH;
    info.coverArea = coverArea;
    info.uvMinX = minU;
    info.uvMinY = minV;
    info.uvMaxX = maxU;
    info.uvMaxY = maxV;

    const float majorCover = std::max(coverW, coverH);
    const float minorCover = std::min(coverW, coverH);
    if (majorCover < kWorldLayerMinMajorCoverage ||
        minorCover < kWorldLayerMinMinorCoverage ||
        coverArea < kWorldLayerMinAreaCoverage) {
        return info;
    }

    // Require magnification on at least one axis so minified layers skip upscaling passes.
    const TextureScale scale = ComputeDrawTextureScale(
        snap, 0, drawMode, vertexStart, vertexCount, indices, indexType, indexCount);
    if (scale.x <= 1.0f && scale.y <= 1.0f) {
        return info;
    }

    const float pxMinX = (clampedMinX * 0.5f + 0.5f) * static_cast<float>(vpW);
    const float pxMaxX = (clampedMaxX * 0.5f + 0.5f) * static_cast<float>(vpW);
    const float pxMinY = (clampedMinY * 0.5f + 0.5f) * static_cast<float>(vpH);
    const float pxMaxY = (clampedMaxY * 0.5f + 0.5f) * static_cast<float>(vpH);

    info.clipMinX = std::clamp(static_cast<int32_t>(std::floor(pxMinX)), 0, vpW - 1);
    info.clipMinY = std::clamp(static_cast<int32_t>(std::floor(pxMinY)), 0, vpH - 1);
    info.clipMaxX = std::clamp(static_cast<int32_t>(std::ceil(pxMaxX)) - 1, info.clipMinX, vpW - 1);
    info.clipMaxY = std::clamp(static_cast<int32_t>(std::ceil(pxMaxY)) - 1, info.clipMinY, vpH - 1);
    info.isWorldLayer = true;
    return info;
}

CapRouting ClassifyCapability(uint32_t cap) {
    switch (cap) {
        case gl_const::kTexture2D:
        case gl_const::kAlphaTest:
        case gl_const::kLighting:
        case gl_const::kColorMaterial:
        case gl_const::kFog:
        case gl_const::kNormalize:
        case gl_const::kRescaleNormal:
        case gl_const::kPointSmooth:
        case gl_const::kLineSmooth:
        case gl_const::kMultisample:
            return CapRouting::kShimOnly;

        case gl_const::kCullFace:
        case gl_const::kDepthTest:
        case gl_const::kStencilTest:
        case gl_const::kDither:
        case gl_const::kBlend:
        case gl_const::kScissorTest:
        case gl_const::kPolygonOffsetFill:
        case gl_const::kSampleAlphaToCoverage:
        case gl_const::kSampleCoverage:
            return CapRouting::kPassThrough;

        default:
            if ((cap >= gl_const::kLight0 && cap <= gl_const::kLight7) ||
                (cap >= gl_const::kClipPlane0 && cap <= gl_const::kClipPlane5) ||
                IsClientArrayCap(cap)) {
                return CapRouting::kShimOnly;
            }
            return CapRouting::kUnsupported;
    }
}

void ConvertFixedAttributesToFloat(
    const void* src,
    int32_t size,
    int32_t stride,
    size_t count,
    std::vector<float>* out) {
    if (out == nullptr) {
        return;
    }
    out->clear();
    if (src == nullptr || size <= 0 || count == 0) {
        return;
    }
    const size_t compCount = static_cast<size_t>(size);
    const size_t byteStride = (stride > 0)
        ? static_cast<size_t>(stride)
        : compCount * sizeof(int32_t);
    out->resize(count * compCount);
    const auto* base = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < count; ++i) {
        const uint8_t* elem = base + i * byteStride;
        for (size_t c = 0; c < compCount; ++c) {
            int32_t fixedVal = 0;
            std::memcpy(&fixedVal, elem + c * sizeof(int32_t), sizeof(int32_t));
            (*out)[i * compCount + c] = core::FixedToFloat(fixedVal);
        }
    }
}

size_t MaxElementIndex(const void* indices, uint32_t indexType, int32_t count) {
    if (indices == nullptr || count <= 0) {
        return 0;
    }
    size_t maxIdx = 0;
    const size_t n = static_cast<size_t>(count);
    if (indexType == gl_const::kUnsignedByte) {
        const auto* ptr = static_cast<const uint8_t*>(indices);
        for (size_t i = 0; i < n; ++i) {
            maxIdx = std::max(maxIdx, static_cast<size_t>(ptr[i]));
        }
    } else if (indexType == gl_const::kUnsignedShort) {
        const auto* ptr = static_cast<const uint16_t*>(indices);
        for (size_t i = 0; i < n; ++i) {
            maxIdx = std::max(maxIdx, static_cast<size_t>(ptr[i]));
        }
    } else {
        // Unsigned int (OES_element_index_uint fallback)
        const auto* ptr = static_cast<const uint32_t*>(indices);
        for (size_t i = 0; i < n; ++i) {
            maxIdx = std::max(maxIdx, static_cast<size_t>(ptr[i]));
        }
    }
    return maxIdx;
}

GlesStateMachine::GlesStateMachine()
    : modelviewStack_(kMaxMatrixStackDepth),
      projectionStack_(kMaxMatrixStackDepth),
      textureStacks_{
          core::MatrixStack(kMaxMatrixStackDepth),
          core::MatrixStack(kMaxMatrixStackDepth),
      } {}

core::MatrixStack& GlesStateMachine::ActiveStack() {
    return const_cast<core::MatrixStack&>(
        static_cast<const GlesStateMachine*>(this)->ActiveStack());
}

const core::MatrixStack& GlesStateMachine::ActiveStack() const {
    switch (matrixMode_) {
        case gl_const::kProjection: return projectionStack_;
        case gl_const::kTexture: return textureStacks_[activeTextureUnit_];
        case gl_const::kModelview:
        default: return modelviewStack_;
    }
}

VertexArrayDesc* GlesStateMachine::FindClientArrayMutable(uint32_t capOrPointerPname) {
    return const_cast<VertexArrayDesc*>(
        static_cast<const GlesStateMachine*>(this)->FindClientArray(capOrPointerPname));
}

const VertexArrayDesc* GlesStateMachine::FindClientArray(uint32_t capOrPointerPname) const {
    switch (capOrPointerPname) {
        case gl_const::kVertexArray:
        case gl_const::kVertexArrayPointer:
            return &vertexArray_;
        case gl_const::kColorArray:
        case gl_const::kColorArrayPointer:
            return &colorArray_;
        case gl_const::kNormalArray:
        case gl_const::kNormalArrayPointer:
            return &normalArray_;
        case gl_const::kTextureCoordArray:
        case gl_const::kTextureCoordArrayPointer:
            return &texCoordArrays_[clientActiveTextureUnit_];
        default:
            return nullptr;
    }
}

void GlesStateMachine::MatrixMode(uint32_t mode) {
    if (mode == gl_const::kModelview ||
        mode == gl_const::kProjection ||
        mode == gl_const::kTexture) {
        matrixMode_ = mode;
    }
}

void GlesStateMachine::LoadIdentity() {
    ActiveStack().LoadIdentity();
}

void GlesStateMachine::LoadMatrixf(const float* m) {
    if (m != nullptr) {
        ActiveStack().Load(core::Mat4::FromFloat(m));
    }
}

void GlesStateMachine::LoadMatrixx(const int32_t* m) {
    if (m != nullptr) {
        ActiveStack().Load(core::Mat4::FromFixed(m));
    }
}

void GlesStateMachine::MultMatrixx(const int32_t* m) {
    if (m != nullptr) {
        ActiveStack().Multiply(core::Mat4::FromFixed(m));
    }
}

bool GlesStateMachine::PushMatrix() {
    return ActiveStack().Push();
}

bool GlesStateMachine::PopMatrix() {
    return ActiveStack().Pop();
}

void GlesStateMachine::Orthox(
    int32_t left, int32_t right, int32_t bottom, int32_t top, int32_t zNear, int32_t zFar) {
    ActiveStack().Multiply(core::Mat4::Ortho(
        core::FixedToFloat(left),
        core::FixedToFloat(right),
        core::FixedToFloat(bottom),
        core::FixedToFloat(top),
        core::FixedToFloat(zNear),
        core::FixedToFloat(zFar)));
}

void GlesStateMachine::Frustumx(
    int32_t left, int32_t right, int32_t bottom, int32_t top, int32_t zNear, int32_t zFar) {
    ActiveStack().Multiply(core::Mat4::Frustum(
        core::FixedToFloat(left),
        core::FixedToFloat(right),
        core::FixedToFloat(bottom),
        core::FixedToFloat(top),
        core::FixedToFloat(zNear),
        core::FixedToFloat(zFar)));
}

void GlesStateMachine::Translatex(int32_t x, int32_t y, int32_t z) {
    ActiveStack().Multiply(core::Mat4::Translation(
        core::FixedToFloat(x),
        core::FixedToFloat(y),
        core::FixedToFloat(z)));
}

void GlesStateMachine::Rotatex(int32_t angle, int32_t x, int32_t y, int32_t z) {
    ActiveStack().Multiply(core::Mat4::Rotation(
        core::FixedToFloat(angle),
        core::FixedToFloat(x),
        core::FixedToFloat(y),
        core::FixedToFloat(z)));
}

void GlesStateMachine::Scalex(int32_t x, int32_t y, int32_t z) {
    ActiveStack().Multiply(core::Mat4::Scale(
        core::FixedToFloat(x),
        core::FixedToFloat(y),
        core::FixedToFloat(z)));
}

core::Mat4 GlesStateMachine::ComputeMvp() const {
    return projectionStack_.Top().Multiply(modelviewStack_.Top());
}

const core::Mat4& GlesStateMachine::TextureMatrix() const {
    return textureStacks_[activeTextureUnit_].Top();
}

bool GlesStateMachine::IsShimCapEnabled(uint32_t cap) const {
    if (cap == gl_const::kTexture2D) {
        return texture2DEnabled_[activeTextureUnit_];
    }
    if (const VertexArrayDesc* arr = FindClientArray(cap); arr != nullptr) {
        return arr->enabled;
    }
    auto it = shimCaps_.find(cap);
    return it != shimCaps_.end() ? it->second : false;
}

CapRouting GlesStateMachine::SetCapability(uint32_t cap, bool enabled) {
    const CapRouting routing = ClassifyCapability(cap);
    if (routing == CapRouting::kShimOnly) {
        if (cap == gl_const::kTexture2D) {
            texture2DEnabled_[activeTextureUnit_] = enabled;
        } else if (VertexArrayDesc* arr = FindClientArrayMutable(cap); arr != nullptr) {
            arr->enabled = enabled;
        } else {
            shimCaps_[cap] = enabled;
        }
    }
    return routing;
}

bool GlesStateMachine::IsEnabled(uint32_t cap, bool* outHandledLocally) const {
    const CapRouting routing = ClassifyCapability(cap);
    if (routing == CapRouting::kShimOnly) {
        if (outHandledLocally != nullptr) {
            *outHandledLocally = true;
        }
        return IsShimCapEnabled(cap);
    }
    if (routing == CapRouting::kUnsupported) {
        if (outHandledLocally != nullptr) {
            *outHandledLocally = true;
        }
        return false;
    }
    if (outHandledLocally != nullptr) {
        *outHandledLocally = false;
    }
    return false;
}

void GlesStateMachine::EnableClientState(uint32_t array) {
    if (VertexArrayDesc* arr = FindClientArrayMutable(array); arr != nullptr) {
        arr->enabled = true;
    }
}

void GlesStateMachine::DisableClientState(uint32_t array) {
    if (VertexArrayDesc* arr = FindClientArrayMutable(array); arr != nullptr) {
        arr->enabled = false;
    }
}

void GlesStateMachine::ClientActiveTexture(uint32_t texture) {
    if (texture >= gl_const::kTexture0 &&
        texture < gl_const::kTexture0 + static_cast<uint32_t>(kMaxTextureUnits)) {
        clientActiveTextureUnit_ = texture - gl_const::kTexture0;
    }
}

void GlesStateMachine::VertexPointer(int32_t size, uint32_t type, int32_t stride, const void* pointer) {
    vertexArray_.size = size;
    vertexArray_.type = type;
    vertexArray_.stride = stride;
    vertexArray_.pointer = pointer;
}

void GlesStateMachine::ColorPointer(int32_t size, uint32_t type, int32_t stride, const void* pointer) {
    colorArray_.size = size;
    colorArray_.type = type;
    colorArray_.stride = stride;
    colorArray_.pointer = pointer;
}

void GlesStateMachine::TexCoordPointer(int32_t size, uint32_t type, int32_t stride, const void* pointer) {
    auto& arr = texCoordArrays_[clientActiveTextureUnit_];
    arr.size = size;
    arr.type = type;
    arr.stride = stride;
    arr.pointer = pointer;
}

void GlesStateMachine::NormalPointer(uint32_t type, int32_t stride, const void* pointer) {
    normalArray_.size = 3;
    normalArray_.type = type;
    normalArray_.stride = stride;
    normalArray_.pointer = pointer;
}

bool GlesStateMachine::GetPointerv(uint32_t pname, void** params) const {
    if (params == nullptr) {
        return false;
    }
    if (const VertexArrayDesc* arr = FindClientArray(pname); arr != nullptr) {
        *params = const_cast<void*>(arr->pointer);
        return true;
    }
    return false;
}

bool GlesStateMachine::GetIntegerv(uint32_t pname, int32_t* params) const {
    if (params == nullptr) {
        return false;
    }
    switch (pname) {
        case gl_const::kMaxTextureUnits:
            *params = static_cast<int32_t>(kMaxTextureUnits);
            return true;
        case gl_const::kMaxLights:
            *params = 8;
            return true;
        case gl_const::kMaxClipPlanes:
            *params = 6;
            return true;
        case gl_const::kMaxModelviewStackDepth:
        case gl_const::kMaxProjectionStackDepth:
        case gl_const::kMaxTextureStackDepth:
            *params = static_cast<int32_t>(kMaxMatrixStackDepth);
            return true;
        case gl_const::kMatrixMode:
            *params = static_cast<int32_t>(matrixMode_);
            return true;
        case gl_const::kModelviewStackDepth:
            *params = static_cast<int32_t>(modelviewStack_.Depth());
            return true;
        case gl_const::kProjectionStackDepth:
            *params = static_cast<int32_t>(projectionStack_.Depth());
            return true;
        case gl_const::kTextureStackDepth:
            *params = static_cast<int32_t>(textureStacks_[activeTextureUnit_].Depth());
            return true;
        case gl_const::kActiveTexture:
            *params = static_cast<int32_t>(gl_const::kTexture0 + activeTextureUnit_);
            return true;
        case gl_const::kClientActiveTexture:
            *params = static_cast<int32_t>(gl_const::kTexture0 + clientActiveTextureUnit_);
            return true;
        case gl_const::kTextureBinding2D:
            *params = static_cast<int32_t>(boundTextures_[activeTextureUnit_]);
            return true;
        case gl_const::kViewport:
            std::memcpy(params, viewport_.data(), sizeof(int32_t) * 4);
            return true;
        case gl_const::kScissorBox:
            std::memcpy(params, scissorBox_.data(), sizeof(int32_t) * 4);
            return true;
        case gl_const::kBlendSrc:
            *params = static_cast<int32_t>(blendSrc_);
            return true;
        case gl_const::kBlendDst:
            *params = static_cast<int32_t>(blendDst_);
            return true;
        case gl_const::kAlphaTestFunc:
            *params = static_cast<int32_t>(alphaFunc_);
            return true;
        case gl_const::kShadeModel:
            *params = static_cast<int32_t>(shadeModel_);
            return true;
        default:
            return false;
    }
}

bool GlesStateMachine::GetFixedv(uint32_t pname, int32_t* params) const {
    if (params == nullptr) {
        return false;
    }
    switch (pname) {
        case gl_const::kModelviewMatrix:
            modelviewStack_.Top().ToFixed(params);
            return true;
        case gl_const::kProjectionMatrix:
            projectionStack_.Top().ToFixed(params);
            return true;
        case gl_const::kTextureMatrix:
            textureStacks_[activeTextureUnit_].Top().ToFixed(params);
            return true;
        case gl_const::kCurrentColor:
            for (size_t i = 0; i < 4; ++i) {
                params[i] = core::FloatToFixed(currentColor_[i]);
            }
            return true;
        case gl_const::kPointSize:
            *params = core::FloatToFixed(pointSize_);
            return true;
        case gl_const::kLineWidth:
            *params = core::FloatToFixed(lineWidth_);
            return true;
        case gl_const::kAlphaTestRef:
            *params = core::FloatToFixed(alphaRef_);
            return true;
        default:
            return false;
    }
}

void GlesStateMachine::ActiveTexture(uint32_t texture) {
    if (texture >= gl_const::kTexture0 &&
        texture < gl_const::kTexture0 + static_cast<uint32_t>(kMaxTextureUnits)) {
        activeTextureUnit_ = texture - gl_const::kTexture0;
    }
}

void GlesStateMachine::BindTexture(uint32_t target, uint32_t texture) {
    if (target == gl_const::kTexture2D) {
        boundTextures_[activeTextureUnit_] = texture;
    }
}

void GlesStateMachine::TexImage2D(
    uint32_t target,
    int32_t level,
    int32_t /*internalFormat*/,
    int32_t width,
    int32_t height,
    uint32_t format) {
    if (target != gl_const::kTexture2D || level != 0) {
        return;
    }
    const uint32_t texId = boundTextures_[activeTextureUnit_];
    if (texId != 0) {
        TextureMetadata meta;
        meta.width = std::max<int32_t>(0, width);
        meta.height = std::max<int32_t>(0, height);
        meta.contentWidth = meta.width;
        meta.contentHeight = meta.height;
        meta.format = format;
        meta.subImageUpdateCount = 0;
        textureMetadata_[texId] = meta;
    }
}

void GlesStateMachine::TexSubImage2D(uint32_t target, int32_t level) {
    TexSubImage2D(target, level, 0, 0, 0, 0);
}

void GlesStateMachine::TexSubImage2D(
    uint32_t target,
    int32_t level,
    int32_t xoffset,
    int32_t yoffset,
    int32_t width,
    int32_t height) {
    if (target != gl_const::kTexture2D || level != 0) {
        return;
    }
    const uint32_t texId = boundTextures_[activeTextureUnit_];
    if (texId == 0) {
        return;
    }
    auto it = textureMetadata_.find(texId);
    if (it == textureMetadata_.end()) {
        return;
    }
    if (it->second.subImageUpdateCount == 0 &&
        xoffset == 0 && yoffset == 0 &&
        width > 0 && height > 0 &&
        width <= it->second.width && height <= it->second.height) {
        it->second.contentWidth = width;
        it->second.contentHeight = height;
    }
    if (it->second.subImageUpdateCount < std::numeric_limits<uint32_t>::max()) {
        ++it->second.subImageUpdateCount;
    }
}

TextureMetadata GlesStateMachine::ActiveTextureMetadata(uint32_t target) const {
    if (target != gl_const::kTexture2D) {
        return TextureMetadata{};
    }
    const uint32_t texId = boundTextures_[activeTextureUnit_];
    if (texId == 0) {
        return TextureMetadata{};
    }
    auto it = textureMetadata_.find(texId);
    return (it != textureMetadata_.end()) ? it->second : TextureMetadata{};
}

void GlesStateMachine::DeleteTextures(size_t count, const uint32_t* textures) {
    if (textures == nullptr) {
        return;
    }
    for (size_t i = 0; i < count; ++i) {
        const uint32_t texId = textures[i];
        if (texId != 0) {
            textureMetadata_.erase(texId);
            for (uint32_t& bound : boundTextures_) {
                if (bound == texId) {
                    bound = 0;
                }
            }
        }
    }
}

void GlesStateMachine::Viewport(int32_t x, int32_t y, int32_t width, int32_t height) {
    viewport_ = {x, y, width, height};
    if (!scissorInitialized_) {
        scissorBox_ = {x, y, std::max<int32_t>(0, width), std::max<int32_t>(0, height)};
    }
}

void GlesStateMachine::Scissor(
    int32_t x,
    int32_t y,
    int32_t width,
    int32_t height,
    int32_t* outClampedWidth,
    int32_t* outClampedHeight) {
    const int32_t cw = std::max<int32_t>(0, width);
    const int32_t ch = std::max<int32_t>(0, height);
    scissorBox_ = {x, y, cw, ch};
    scissorInitialized_ = true;
    if (outClampedWidth != nullptr) *outClampedWidth = cw;
    if (outClampedHeight != nullptr) *outClampedHeight = ch;
}

void GlesStateMachine::BlendFunc(uint32_t sfactor, uint32_t dfactor) {
    blendSrc_ = sfactor;
    blendDst_ = dfactor;
}

void GlesStateMachine::Color4x(int32_t r, int32_t g, int32_t b, int32_t a) {
    currentColor_ = {
        core::FixedToFloat(r),
        core::FixedToFloat(g),
        core::FixedToFloat(b),
        core::FixedToFloat(a),
    };
}

void GlesStateMachine::TexEnvf(uint32_t target, uint32_t pname, float param) {
    if (target != gl_const::kTextureEnv) {
        return;
    }
    if (pname == gl_const::kTextureEnvMode) {
        texEnvMode_[activeTextureUnit_] = static_cast<uint32_t>(param);
    }
}

void GlesStateMachine::TexEnvx(uint32_t target, uint32_t pname, int32_t param) {
    if (target != gl_const::kTextureEnv) {
        return;
    }
    if (pname == gl_const::kTextureEnvMode) {
        // Note: glTexEnvx passes the enum value directly as GLfixed (e.g. GL_MODULATE=0x2100),
        // not scaled by 65536.
        texEnvMode_[activeTextureUnit_] = static_cast<uint32_t>(param);
    }
}

void GlesStateMachine::TexEnvxv(uint32_t target, uint32_t pname, const int32_t* params) {
    if (target != gl_const::kTextureEnv || params == nullptr) {
        return;
    }
    if (pname == gl_const::kTextureEnvMode) {
        texEnvMode_[activeTextureUnit_] = static_cast<uint32_t>(params[0]);
    } else if (pname == gl_const::kTextureEnvColor) {
        for (size_t i = 0; i < 4; ++i) {
            texEnvColor_[activeTextureUnit_][i] = std::clamp(core::FixedToFloat(params[i]), 0.0f, 1.0f);
        }
    }
}

void GlesStateMachine::AlphaFunc(uint32_t func, float ref) {
    if (func >= gl_const::kNever && func <= gl_const::kAlways) {
        alphaFunc_ = func;
    }
    alphaRef_ = std::clamp(ref, 0.0f, 1.0f);
}

void GlesStateMachine::PointSizex(int32_t size) {
    const float f = core::FixedToFloat(size);
    if (f > 0.0f) {
        pointSize_ = f;
    }
}

float GlesStateMachine::LineWidthx(int32_t width) {
    const float f = core::FixedToFloat(width);
    if (f > 0.0f) {
        lineWidth_ = f;
    }
    return lineWidth_;
}

void GlesStateMachine::ShadeModel(uint32_t mode) {
    if (mode == gl_const::kFlat || mode == gl_const::kSmooth) {
        shadeModel_ = mode;
    }
}

void GlesStateMachine::Lightxv(uint32_t /*light*/, uint32_t /*pname*/, const int32_t* /*params*/) {
    // 2D game rendering in Inotia 4 does not rely on fixed-function lighting;
    // retained as a no-op stub until runtime tracing shows lighting enabled.
}

DrawStateSnapshot GlesStateMachine::BuildDrawState() const {
    DrawStateSnapshot snap;
    snap.viewport = viewport_;
    snap.mvp = ComputeMvp();
    snap.texMatrix = textureStacks_[0].Top();
    snap.texMatrix1 = textureStacks_[1].Top();

    auto populateTexUnit = [&](size_t unit,
                               bool* outUse,
                               bool* outAlpha,
                               uint32_t* outBound,
                               uint32_t* outEnvMode,
                               TextureMetadata* outMeta,
                               VertexArrayDesc* outArray) {
        *outBound = boundTextures_[unit];
        *outUse = texture2DEnabled_[unit] &&
                  *outBound != 0 &&
                  texCoordArrays_[unit].enabled &&
                  texCoordArrays_[unit].pointer != nullptr;
        if (*outUse) {
            auto metaIt = textureMetadata_.find(*outBound);
            if (metaIt != textureMetadata_.end()) {
                *outMeta = metaIt->second;
                *outAlpha = (metaIt->second.format == gl_const::kAlpha);
            } else {
                *outMeta = TextureMetadata{};
                *outAlpha = false;
            }
        } else {
            *outMeta = TextureMetadata{};
            *outAlpha = false;
        }
        *outEnvMode = texEnvMode_[unit];
        *outArray = texCoordArrays_[unit];
    };

    populateTexUnit(
        0,
        &snap.useTexture,
        &snap.textureIsAlpha,
        &snap.boundTexture,
        &snap.texEnvMode,
        &snap.textureMeta,
        &snap.texCoordArray);
    populateTexUnit(
        1,
        &snap.useTexture1,
        &snap.texture1IsAlpha,
        &snap.boundTexture1,
        &snap.texEnvMode1,
        &snap.texture1Meta,
        &snap.texCoordArray1);

    snap.useColorArray = colorArray_.enabled && colorArray_.pointer != nullptr;
    snap.currentColor = currentColor_;
    snap.alphaTestEnabled = IsShimCapEnabled(gl_const::kAlphaTest);
    snap.alphaFunc = alphaFunc_;
    snap.alphaRef = alphaRef_;
    snap.pointSize = pointSize_;
    snap.vertexArray = vertexArray_;
    snap.colorArray = colorArray_;
    return snap;
}

} // namespace inotia4::bridge::gles_shim
