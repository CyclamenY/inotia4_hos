#include "bridge/gles_shim/gles_state_machine.h"

#include <algorithm>
#include <cstring>

namespace inotia4::bridge::gles_shim {
namespace {

bool IsClientArrayCap(uint32_t cap) {
    return cap == gl_const::kVertexArray ||
           cap == gl_const::kNormalArray ||
           cap == gl_const::kColorArray ||
           cap == gl_const::kTextureCoordArray;
}

} // namespace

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

void GlesStateMachine::TexImage2DFormat(
    uint32_t target,
    int32_t level,
    int32_t /*internalFormat*/,
    uint32_t format) {
    if (target != gl_const::kTexture2D || level != 0) {
        return;
    }
    const uint32_t texId = boundTextures_[activeTextureUnit_];
    if (texId != 0) {
        textureFormats_[texId] = format;
    }
}

void GlesStateMachine::DeleteTextures(size_t count, const uint32_t* textures) {
    if (textures == nullptr) {
        return;
    }
    for (size_t i = 0; i < count; ++i) {
        const uint32_t texId = textures[i];
        if (texId != 0) {
            textureFormats_.erase(texId);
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
    snap.mvp = ComputeMvp();
    snap.texMatrix = textureStacks_[0].Top();
    snap.texMatrix1 = textureStacks_[1].Top();

    auto populateTexUnit = [&](size_t unit,
                               bool* outUse,
                               bool* outAlpha,
                               uint32_t* outBound,
                               uint32_t* outEnvMode,
                               VertexArrayDesc* outArray) {
        *outBound = boundTextures_[unit];
        *outUse = texture2DEnabled_[unit] &&
                  *outBound != 0 &&
                  texCoordArrays_[unit].enabled &&
                  texCoordArrays_[unit].pointer != nullptr;
        if (*outUse) {
            auto fmtIt = textureFormats_.find(*outBound);
            *outAlpha = (fmtIt != textureFormats_.end() && fmtIt->second == gl_const::kAlpha);
        } else {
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
        &snap.texCoordArray);
    populateTexUnit(
        1,
        &snap.useTexture1,
        &snap.texture1IsAlpha,
        &snap.boundTexture1,
        &snap.texEnvMode1,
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
