#ifndef INOTIA4_BRIDGE_GLES_SHIM_GLES_ENUMS_H_
#define INOTIA4_BRIDGE_GLES_SHIM_GLES_ENUMS_H_

#include <cstdint>

namespace inotia4::bridge::gles_shim::gl_const {

// Matrix modes & stack queries
constexpr uint32_t kModelview = 0x1700;
constexpr uint32_t kProjection = 0x1701;
constexpr uint32_t kTexture = 0x1702;

constexpr uint32_t kMatrixMode = 0x0BA0;
constexpr uint32_t kModelviewStackDepth = 0x0BA3;
constexpr uint32_t kProjectionStackDepth = 0x0BA4;
constexpr uint32_t kTextureStackDepth = 0x0BA5;
constexpr uint32_t kModelviewMatrix = 0x0BA6;
constexpr uint32_t kProjectionMatrix = 0x0BA7;
constexpr uint32_t kTextureMatrix = 0x0BA8;
constexpr uint32_t kMaxLights = 0x0D31;
constexpr uint32_t kMaxClipPlanes = 0x0D32;
constexpr uint32_t kMaxModelviewStackDepth = 0x0D36;
constexpr uint32_t kMaxProjectionStackDepth = 0x0D38;
constexpr uint32_t kMaxTextureStackDepth = 0x0D39;
constexpr uint32_t kMaxTextureUnits = 0x84E2;

// Client array capabilities & pointers
constexpr uint32_t kVertexArray = 0x8074;
constexpr uint32_t kNormalArray = 0x8075;
constexpr uint32_t kColorArray = 0x8076;
constexpr uint32_t kTextureCoordArray = 0x8078;

constexpr uint32_t kVertexArrayPointer = 0x808E;
constexpr uint32_t kNormalArrayPointer = 0x808F;
constexpr uint32_t kColorArrayPointer = 0x8090;
constexpr uint32_t kTextureCoordArrayPointer = 0x8092;

// Server capabilities: GLES 1.1 fixed-function only (must be intercepted, never sent to GLES 2.0)
constexpr uint32_t kTexture2D = 0x0DE1;
constexpr uint32_t kAlphaTest = 0x0BC0;
constexpr uint32_t kLighting = 0x0B50;
constexpr uint32_t kColorMaterial = 0x0B57;
constexpr uint32_t kFog = 0x0B60;
constexpr uint32_t kNormalize = 0x0BA1;
constexpr uint32_t kRescaleNormal = 0x803A;
constexpr uint32_t kPointSmooth = 0x0B10;
constexpr uint32_t kLineSmooth = 0x0B20;
constexpr uint32_t kMultisample = 0x809D;
constexpr uint32_t kClipPlane0 = 0x3000;
constexpr uint32_t kClipPlane5 = 0x3005;
constexpr uint32_t kLight0 = 0x4000;
constexpr uint32_t kLight7 = 0x4007;

// Server capabilities: valid in GLES 2.0 (pass-through)
constexpr uint32_t kCullFace = 0x0B44;
constexpr uint32_t kDepthTest = 0x0B71;
constexpr uint32_t kStencilTest = 0x0B90;
constexpr uint32_t kDither = 0x0BD0;
constexpr uint32_t kBlend = 0x0BE2;
constexpr uint32_t kScissorTest = 0x0C11;
constexpr uint32_t kPolygonOffsetFill = 0x8037;
constexpr uint32_t kSampleAlphaToCoverage = 0x809E;
constexpr uint32_t kSampleCoverage = 0x80A0;

// Texture units, env modes & queries
constexpr uint32_t kTexture0 = 0x84C0;
constexpr uint32_t kTexture1 = 0x84C1;
constexpr uint32_t kActiveTexture = 0x84E0;
constexpr uint32_t kClientActiveTexture = 0x84E1;
constexpr uint32_t kTextureBinding2D = 0x8069;

constexpr uint32_t kTextureEnv = 0x2300;
constexpr uint32_t kTextureEnvMode = 0x2200;
constexpr uint32_t kTextureEnvColor = 0x2201;
constexpr uint32_t kAdd = 0x0104;
constexpr uint32_t kReplace = 0x1E01;
constexpr uint32_t kModulate = 0x2100;
constexpr uint32_t kDecal = 0x2101;

// Alpha test comparison functions & queries
constexpr uint32_t kNever = 0x0200;
constexpr uint32_t kLess = 0x0201;
constexpr uint32_t kEqual = 0x0202;
constexpr uint32_t kLequal = 0x0203;
constexpr uint32_t kGreater = 0x0204;
constexpr uint32_t kNotequal = 0x0205;
constexpr uint32_t kGequal = 0x0206;
constexpr uint32_t kAlways = 0x0207;
constexpr uint32_t kAlphaTestFunc = 0x0BC1;
constexpr uint32_t kAlphaTestRef = 0x0BC2;

// Blend & scissor state queries and factors
constexpr uint32_t kZero = 0;
constexpr uint32_t kOne = 1;
constexpr uint32_t kSrcAlpha = 0x0302;
constexpr uint32_t kOneMinusSrcAlpha = 0x0303;
constexpr uint32_t kBlendDst = 0x0BE0;
constexpr uint32_t kBlendSrc = 0x0BE1;
constexpr uint32_t kScissorBox = 0x0C10;

// Misc queries & types
constexpr uint32_t kCurrentColor = 0x0B00;
constexpr uint32_t kPointSize = 0x0B11;
constexpr uint32_t kLineWidth = 0x0B21;
constexpr uint32_t kShadeModel = 0x0B54;
constexpr uint32_t kViewport = 0x0BA2;
constexpr uint32_t kFlat = 0x1D00;
constexpr uint32_t kSmooth = 0x1D01;

constexpr uint32_t kByte = 0x1400;
constexpr uint32_t kUnsignedByte = 0x1401;
constexpr uint32_t kShort = 0x1402;
constexpr uint32_t kUnsignedShort = 0x1403;
constexpr uint32_t kUnsignedInt = 0x1405;
constexpr uint32_t kFloat = 0x1406;
constexpr uint32_t kFixed = 0x140C;

constexpr uint32_t kPoints = 0x0000;
constexpr uint32_t kLines = 0x0001;
constexpr uint32_t kTriangles = 0x0004;
constexpr uint32_t kTriangleStrip = 0x0005;
constexpr uint32_t kTriangleFan = 0x0006;

// Texture pixel formats
constexpr uint32_t kAlpha = 0x1906;
constexpr uint32_t kRgb = 0x1907;
constexpr uint32_t kRgba = 0x1908;
constexpr uint32_t kLuminance = 0x1909;
constexpr uint32_t kLuminanceAlpha = 0x190A;

} // namespace inotia4::bridge::gles_shim::gl_const

#endif // INOTIA4_BRIDGE_GLES_SHIM_GLES_ENUMS_H_
