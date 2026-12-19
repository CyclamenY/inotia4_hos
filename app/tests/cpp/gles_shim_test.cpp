#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <unordered_set>

#include "bridge/gles_shim/gles_enums.h"
#include "bridge/gles_shim/gles_state_machine.h"
#include "bridge/gles_shim/gles_symbol_table.h"
#include "bridge/loader/symbol_router.h"

namespace {

using namespace inotia4::bridge::gles_shim;
using inotia4::core::FloatToFixed;

TEST(GlesStateMachineTest, FiltersFixedFunctionCapsFromPassThroughCaps) {
    GlesStateMachine state;

    EXPECT_EQ(state.SetCapability(gl_const::kTexture2D, true), CapRouting::kShimOnly);
    EXPECT_EQ(state.SetCapability(gl_const::kAlphaTest, true), CapRouting::kShimOnly);
    EXPECT_EQ(state.SetCapability(gl_const::kLighting, true), CapRouting::kShimOnly);
    EXPECT_EQ(state.SetCapability(gl_const::kBlend, true), CapRouting::kPassThrough);
    EXPECT_EQ(state.SetCapability(gl_const::kScissorTest, false), CapRouting::kPassThrough);

    bool handled = false;
    EXPECT_TRUE(state.IsEnabled(gl_const::kTexture2D, &handled));
    EXPECT_TRUE(handled);

    EXPECT_TRUE(state.IsEnabled(gl_const::kAlphaTest, &handled));
    EXPECT_TRUE(handled);

    EXPECT_EQ(state.SetCapability(gl_const::kTexture2D, false), CapRouting::kShimOnly);
    EXPECT_FALSE(state.IsEnabled(gl_const::kTexture2D, &handled));
    EXPECT_TRUE(handled);

    // Pass-through caps defer to real GLES 2.0 glIsEnabled.
    EXPECT_FALSE(state.IsEnabled(gl_const::kBlend, &handled));
    EXPECT_FALSE(handled);
}

TEST(GlesStateMachineTest, HandlesLegacyIntegerAndFixedQueries) {
    GlesStateMachine state;

    int32_t maxUnits = 0;
    ASSERT_TRUE(state.GetIntegerv(gl_const::kMaxTextureUnits, &maxUnits));
    EXPECT_GE(maxUnits, 2);

    int32_t maxDepth = 0;
    ASSERT_TRUE(state.GetIntegerv(gl_const::kMaxModelviewStackDepth, &maxDepth));
    EXPECT_GE(maxDepth, 32);

    state.MatrixMode(gl_const::kModelview);
    state.LoadIdentity();
    state.Translatex(FloatToFixed(12.5f), FloatToFixed(-4.0f), 0);

    int32_t mode = 0;
    ASSERT_TRUE(state.GetIntegerv(gl_const::kMatrixMode, &mode));
    EXPECT_EQ(static_cast<uint32_t>(mode), gl_const::kModelview);

    int32_t fixedMat[16]{};
    ASSERT_TRUE(state.GetFixedv(gl_const::kModelviewMatrix, fixedMat));
    EXPECT_EQ(fixedMat[0], FloatToFixed(1.0f));
    EXPECT_EQ(fixedMat[12], FloatToFixed(12.5f));
    EXPECT_EQ(fixedMat[13], FloatToFixed(-4.0f));

    // GLES 2.0 query (not shim-owned) returns false so driver handles it.
    int32_t unknown = 0;
    EXPECT_FALSE(state.GetIntegerv(0x0D33 /* GL_MAX_TEXTURE_SIZE */, &unknown));
}

TEST(GlesStateMachineTest, MatrixStacksIsolateModesAndComputeMvp) {
    GlesStateMachine state;

    state.MatrixMode(gl_const::kProjection);
    state.LoadIdentity();
    state.Orthox(0, FloatToFixed(800.0f), FloatToFixed(480.0f), 0, FloatToFixed(-1.0f), FloatToFixed(1.0f));

    state.MatrixMode(gl_const::kModelview);
    state.LoadIdentity();
    state.Translatex(FloatToFixed(400.0f), FloatToFixed(240.0f), 0);

    const auto mvp = state.ComputeMvp();
    // Clip position of local (0, 0, 0) translated to center (400, 240) should be (0, 0).
    EXPECT_NEAR(mvp.At(0, 3), 0.0f, 1e-4f);
    EXPECT_NEAR(mvp.At(1, 3), 0.0f, 1e-4f);

    // Pushing 31 more times reaches depth 32; 32nd push must fail safely without crash.
    for (int i = 0; i < 31; ++i) {
        EXPECT_TRUE(state.PushMatrix());
    }
    EXPECT_FALSE(state.PushMatrix());
    for (int i = 0; i < 31; ++i) {
        EXPECT_TRUE(state.PopMatrix());
    }
    EXPECT_FALSE(state.PopMatrix());
}

TEST(GlesStateMachineTest, TracksViewportAndActiveTextureBindings) {
    GlesStateMachine state;

    state.Viewport(10, 20, 1280, 720);
    int32_t vp[4]{};
    ASSERT_TRUE(state.GetIntegerv(gl_const::kViewport, vp));
    EXPECT_EQ(vp[0], 10);
    EXPECT_EQ(vp[1], 20);
    EXPECT_EQ(vp[2], 1280);
    EXPECT_EQ(vp[3], 720);

    state.ActiveTexture(gl_const::kTexture1);
    state.BindTexture(gl_const::kTexture2D, 42);
    int32_t activeTex = 0;
    int32_t boundTex = 0;
    ASSERT_TRUE(state.GetIntegerv(gl_const::kActiveTexture, &activeTex));
    ASSERT_TRUE(state.GetIntegerv(gl_const::kTextureBinding2D, &boundTex));
    EXPECT_EQ(static_cast<uint32_t>(activeTex), gl_const::kTexture1);
    EXPECT_EQ(boundTex, 42);
}

TEST(GlesStateMachineTest, TracksClientArraysPerUnitAndGetPointerv) {
    GlesStateMachine state;

    const float verts[6] = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f};
    const uint8_t colors[12] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255};
    const int32_t tex0[6] = {0, 0, 65536, 0, 0, 65536};
    const int32_t tex1[6] = {32768, 32768, 65536, 65536, 0, 0};
    const float normals[9] = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f};

    state.EnableClientState(gl_const::kVertexArray);
    state.EnableClientState(gl_const::kColorArray);
    state.VertexPointer(2, gl_const::kFloat, 0, verts);
    state.ColorPointer(4, gl_const::kUnsignedByte, 0, colors);
    state.NormalPointer(gl_const::kFloat, 0, normals);

    state.ClientActiveTexture(gl_const::kTexture0);
    state.EnableClientState(gl_const::kTextureCoordArray);
    state.TexCoordPointer(2, gl_const::kFixed, 0, tex0);

    state.ClientActiveTexture(gl_const::kTexture1);
    state.TexCoordPointer(2, gl_const::kFixed, 8, tex1);

    bool handled = false;
    EXPECT_TRUE(state.IsEnabled(gl_const::kVertexArray, &handled));
    EXPECT_TRUE(handled);
    EXPECT_TRUE(state.IsEnabled(gl_const::kColorArray, &handled));
    EXPECT_TRUE(handled);
    // Unit 1 texture coord array was not enabled even though unit 0 was.
    EXPECT_FALSE(state.IsEnabled(gl_const::kTextureCoordArray, &handled));
    EXPECT_TRUE(handled);

    void* ptr = nullptr;
    ASSERT_TRUE(state.GetPointerv(gl_const::kVertexArrayPointer, &ptr));
    EXPECT_EQ(ptr, verts);
    ASSERT_TRUE(state.GetPointerv(gl_const::kColorArrayPointer, &ptr));
    EXPECT_EQ(ptr, colors);
    ASSERT_TRUE(state.GetPointerv(gl_const::kNormalArrayPointer, &ptr));
    EXPECT_EQ(ptr, normals);
    ASSERT_TRUE(state.GetPointerv(gl_const::kTextureCoordArrayPointer, &ptr));
    EXPECT_EQ(ptr, tex1);

    state.ClientActiveTexture(gl_const::kTexture0);
    EXPECT_TRUE(state.IsEnabled(gl_const::kTextureCoordArray, &handled));
    ASSERT_TRUE(state.GetPointerv(gl_const::kTextureCoordArrayPointer, &ptr));
    EXPECT_EQ(ptr, tex0);
}

TEST(GlesStateMachineTest, ConvertsFixedAttributesWithAndWithoutStride) {
    // Tightly packed (stride = 0): 3 vertices of 2 GLfixed components each.
    const std::array<int32_t, 6> packed = {
        FloatToFixed(10.0f), FloatToFixed(-5.5f),
        FloatToFixed(0.25f), FloatToFixed(1.0f),
        FloatToFixed(-2.0f), FloatToFixed(3.5f),
    };
    std::vector<float> out;
    ConvertFixedAttributesToFloat(packed.data(), 2, 0, 3, &out);
    ASSERT_EQ(out.size(), 6u);
    EXPECT_FLOAT_EQ(out[0], 10.0f);
    EXPECT_FLOAT_EQ(out[1], -5.5f);
    EXPECT_FLOAT_EQ(out[2], 0.25f);
    EXPECT_FLOAT_EQ(out[3], 1.0f);
    EXPECT_FLOAT_EQ(out[4], -2.0f);
    EXPECT_FLOAT_EQ(out[5], 3.5f);

    // Interleaved: [x, y, pad] per vertex -> stride = 12 bytes.
    struct InterleavedVertex {
        int32_t x;
        int32_t y;
        uint32_t colorTag;
    };
    const std::array<InterleavedVertex, 2> interleaved = {{
        {FloatToFixed(1.5f), FloatToFixed(2.0f), 0xDEADBEEFu},
        {FloatToFixed(-3.0f), FloatToFixed(4.5f), 0xCAFEBABEu},
    }};
    ConvertFixedAttributesToFloat(
        interleaved.data(), 2, static_cast<int32_t>(sizeof(InterleavedVertex)), 2, &out);
    ASSERT_EQ(out.size(), 4u);
    EXPECT_FLOAT_EQ(out[0], 1.5f);
    EXPECT_FLOAT_EQ(out[1], 2.0f);
    EXPECT_FLOAT_EQ(out[2], -3.0f);
    EXPECT_FLOAT_EQ(out[3], 4.5f);

    // Indexed draw max-index calculation for GL_UNSIGNED_SHORT indices.
    const std::array<uint16_t, 6> indices = {0, 2, 1, 2, 5, 3};
    EXPECT_EQ(MaxElementIndex(indices.data(), gl_const::kUnsignedShort, 6), 5u);
}

TEST(GlesStateMachineTest, BuildsDrawStateForTexEnvAlphaTestAndConstantColor) {
    GlesStateMachine state;

    state.Color4x(FloatToFixed(0.5f), FloatToFixed(0.25f), FloatToFixed(1.0f), FloatToFixed(0.75f));
    state.SetCapability(gl_const::kTexture2D, true);
    state.BindTexture(gl_const::kTexture2D, 7);
    state.ClientActiveTexture(gl_const::kTexture0);
    state.EnableClientState(gl_const::kTextureCoordArray);
    const float uvs[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    state.TexCoordPointer(2, gl_const::kFloat, 0, uvs);

    state.TexEnvx(gl_const::kTextureEnv, gl_const::kTextureEnvMode, static_cast<int32_t>(gl_const::kReplace));
    state.SetCapability(gl_const::kAlphaTest, true);
    state.AlphaFunc(gl_const::kGreater, 0.1f);
    state.PointSizex(FloatToFixed(6.0f));

    // Disabling GL_TEXTURE_2D on unit 1 must not affect unit 0.
    state.ActiveTexture(gl_const::kTexture1);
    state.SetCapability(gl_const::kTexture2D, false);
    state.ActiveTexture(gl_const::kTexture0);
    bool handled = false;
    EXPECT_TRUE(state.IsEnabled(gl_const::kTexture2D, &handled));
    EXPECT_TRUE(handled);

    const DrawStateSnapshot snap = state.BuildDrawState();
    EXPECT_TRUE(snap.useTexture);
    EXPECT_EQ(snap.boundTexture, 7u);
    EXPECT_EQ(snap.texEnvMode, gl_const::kReplace);
    EXPECT_FALSE(snap.useColorArray);
    EXPECT_FLOAT_EQ(snap.currentColor[0], 0.5f);
    EXPECT_FLOAT_EQ(snap.currentColor[3], 0.75f);
    EXPECT_TRUE(snap.alphaTestEnabled);
    EXPECT_EQ(snap.alphaFunc, gl_const::kGreater);
    EXPECT_FLOAT_EQ(snap.alphaRef, 0.1f);
    EXPECT_FLOAT_EQ(snap.pointSize, 6.0f);
}

TEST(GlesStateMachineTest, SupportsLoadMultScaleAndMiscFixedStates) {
    GlesStateMachine state;
    state.MatrixMode(gl_const::kModelview);

    float matF[16]{};
    matF[0] = 1.0f;
    matF[5] = 1.0f;
    matF[10] = 1.0f;
    matF[15] = 1.0f;
    matF[12] = 3.0f;
    state.LoadMatrixf(matF);

    int32_t matX[16]{};
    matX[0] = FloatToFixed(2.0f);
    matX[5] = FloatToFixed(2.0f);
    matX[10] = FloatToFixed(1.0f);
    matX[15] = FloatToFixed(1.0f);
    state.MultMatrixx(matX);
    state.Scalex(FloatToFixed(0.5f), FloatToFixed(3.0f), FloatToFixed(1.0f));

    int32_t outMat[16]{};
    ASSERT_TRUE(state.GetFixedv(gl_const::kModelviewMatrix, outMat));
    EXPECT_EQ(outMat[0], FloatToFixed(1.0f));
    EXPECT_EQ(outMat[5], FloatToFixed(6.0f));
    EXPECT_EQ(outMat[12], FloatToFixed(3.0f));

    state.LoadMatrixx(matX);
    ASSERT_TRUE(state.GetFixedv(gl_const::kModelviewMatrix, outMat));
    EXPECT_EQ(outMat[0], FloatToFixed(2.0f));
    EXPECT_EQ(outMat[12], 0);

    state.TexEnvf(gl_const::kTextureEnv, gl_const::kTextureEnvMode, static_cast<float>(gl_const::kAdd));
    EXPECT_EQ(state.BuildDrawState().texEnvMode, gl_const::kAdd);

    EXPECT_FLOAT_EQ(state.LineWidthx(FloatToFixed(2.5f)), 2.5f);
    int32_t lineW = 0;
    ASSERT_TRUE(state.GetFixedv(gl_const::kLineWidth, &lineW));
    EXPECT_EQ(lineW, FloatToFixed(2.5f));

    state.ShadeModel(gl_const::kFlat);
    int32_t shade = 0;
    ASSERT_TRUE(state.GetIntegerv(gl_const::kShadeModel, &shade));
    EXPECT_EQ(static_cast<uint32_t>(shade), gl_const::kFlat);

    const std::array<int32_t, 4> ambient = {0, 0, 0, FloatToFixed(1.0f)};
    state.Lightxv(gl_const::kLight0, 0x1200 /* GL_AMBIENT */, ambient.data());
}

TEST(GlesSymbolTableTest, CoversAll58UniqueGlImportsAndOverridesSystemFallback) {
    const auto& symbols = ExpectedGlesImports();
    EXPECT_EQ(symbols.size(), 58u);

    std::unordered_set<std::string_view> uniqueNames(symbols.begin(), symbols.end());
    EXPECT_EQ(uniqueNames.size(), 58u);
    for (std::string_view name : symbols) {
        EXPECT_EQ(name.rfind("gl", 0), 0u) << name;
    }

    // Key symbols that must never fall through to libGLESv3.so or unresolved stubs.
    EXPECT_EQ(uniqueNames.count("glGetPointerv"), 1u);
    EXPECT_EQ(uniqueNames.count("glGetFixedv"), 1u);
    EXPECT_EQ(uniqueNames.count("glAlphaFunc"), 1u);
    EXPECT_EQ(uniqueNames.count("glDrawArrays"), 1u);
    EXPECT_EQ(uniqueNames.count("glDrawElements"), 1u);
    EXPECT_EQ(uniqueNames.count("glLightxv"), 1u);

    inotia4::bridge::loader::SymbolRouter router;
    uintptr_t dummyAddr = 0x1000;
    for (std::string_view name : symbols) {
        router.RegisterGlesShim(std::string(name), dummyAddr);
        dummyAddr += 4;
    }
    router.SetSystemFallback([](std::string_view /*name*/) -> uintptr_t {
        return 0xDEAD0000u;
    });

    const auto ptrRes = router.Resolve("glGetPointerv");
    EXPECT_EQ(ptrRes.source, inotia4::bridge::loader::SymbolSource::kGlesShim);
    EXPECT_NE(ptrRes.address, 0xDEAD0000u);

    const auto enableRes = router.Resolve("glEnable");
    EXPECT_EQ(enableRes.source, inotia4::bridge::loader::SymbolSource::kGlesShim);
    EXPECT_NE(enableRes.address, 0xDEAD0000u);
}

TEST(GlesStateMachineTest, TexImage2DFormatAndDeleteTexturesTrackAlphaTexture) {
    GlesStateMachine state;

    static const float kTexCoords[8] = {0, 0, 1, 0, 0, 1, 1, 1};
    state.SetCapability(gl_const::kTexture2D, true);
    state.EnableClientState(gl_const::kTextureCoordArray);
    state.TexCoordPointer(2, gl_const::kFloat, 0, kTexCoords);

    state.ActiveTexture(gl_const::kTexture0);
    state.BindTexture(gl_const::kTexture2D, 42);
    state.TexImage2DFormat(gl_const::kTexture2D, 0, gl_const::kAlpha, gl_const::kAlpha);

    DrawStateSnapshot snap = state.BuildDrawState();
    EXPECT_TRUE(snap.textureIsAlpha);

    // Mip levels > 0 must not alter level-0 base format tracking.
    state.TexImage2DFormat(gl_const::kTexture2D, 1, gl_const::kRgba, gl_const::kRgba);
    EXPECT_TRUE(state.BuildDrawState().textureIsAlpha);

    // Level 0 re-upload with RGBA clears alpha-only flag.
    state.TexImage2DFormat(gl_const::kTexture2D, 0, gl_const::kRgba, gl_const::kRgba);
    EXPECT_FALSE(state.BuildDrawState().textureIsAlpha);

    // Deleting texture removes cached format even if ID is reused later.
    state.TexImage2DFormat(gl_const::kTexture2D, 0, gl_const::kAlpha, gl_const::kAlpha);
    EXPECT_TRUE(state.BuildDrawState().textureIsAlpha);
    const uint32_t texId = 42;
    state.DeleteTextures(1, &texId);
    EXPECT_FALSE(state.BuildDrawState().textureIsAlpha);
}

TEST(GlesStateMachineTest, BuildsDrawStateForMultiTextureUnit1AndPerUnitTexMatrix) {
    GlesStateMachine state;

    static const float kUv0[8] = {0, 0, 1, 0, 0, 1, 1, 1};
    static const float kUv1[8] = {0.2f, 0.2f, 0.8f, 0.2f, 0.2f, 0.8f, 0.8f, 0.8f};

    state.ActiveTexture(gl_const::kTexture0);
    state.SetCapability(gl_const::kTexture2D, true);
    state.BindTexture(gl_const::kTexture2D, 10);
    state.TexImage2DFormat(gl_const::kTexture2D, 0, gl_const::kRgba, gl_const::kRgba);
    state.TexEnvx(gl_const::kTextureEnv, gl_const::kTextureEnvMode, static_cast<int32_t>(gl_const::kReplace));
    state.ClientActiveTexture(gl_const::kTexture0);
    state.EnableClientState(gl_const::kTextureCoordArray);
    state.TexCoordPointer(2, gl_const::kFloat, 0, kUv0);

    state.MatrixMode(gl_const::kTexture);
    state.Scalex(FloatToFixed(2.0f), FloatToFixed(2.0f), FloatToFixed(1.0f));

    state.ActiveTexture(gl_const::kTexture1);
    state.SetCapability(gl_const::kTexture2D, true);
    state.BindTexture(gl_const::kTexture2D, 20);
    state.TexImage2DFormat(gl_const::kTexture2D, 0, gl_const::kAlpha, gl_const::kAlpha);
    state.TexEnvx(gl_const::kTextureEnv, gl_const::kTextureEnvMode, static_cast<int32_t>(gl_const::kModulate));
    state.ClientActiveTexture(gl_const::kTexture1);
    state.EnableClientState(gl_const::kTextureCoordArray);
    state.TexCoordPointer(2, gl_const::kFloat, 0, kUv1);

    const DrawStateSnapshot snap = state.BuildDrawState();
    EXPECT_TRUE(snap.useTexture);
    EXPECT_FALSE(snap.textureIsAlpha);
    EXPECT_EQ(snap.boundTexture, 10u);
    EXPECT_EQ(snap.texEnvMode, gl_const::kReplace);
    EXPECT_FLOAT_EQ(snap.texMatrix.m[0], 2.0f);

    EXPECT_TRUE(snap.useTexture1);
    EXPECT_TRUE(snap.texture1IsAlpha);
    EXPECT_EQ(snap.boundTexture1, 20u);
    EXPECT_EQ(snap.texEnvMode1, gl_const::kModulate);
    EXPECT_EQ(snap.texCoordArray1.pointer, kUv1);
    EXPECT_FLOAT_EQ(snap.texMatrix1.m[0], 1.0f);

    const uint32_t deletedTex1 = 20;
    state.DeleteTextures(1, &deletedTex1);
    EXPECT_FALSE(state.BuildDrawState().useTexture1);
}

TEST(GlesStateMachineTest, TracksBlendFuncAndScissorClampingWithIntegerQueries) {
    GlesStateMachine state;

    // Prior to explicit glScissor, first Viewport seeds GL_SCISSOR_BOX per GLES spec.
    state.Viewport(0, 0, 2848, 1320);
    int32_t initialBox[4]{};
    ASSERT_TRUE(state.GetIntegerv(gl_const::kScissorBox, initialBox));
    EXPECT_EQ(initialBox[2], 2848);
    EXPECT_EQ(initialBox[3], 1320);

    int32_t src = -1;
    int32_t dst = -1;
    ASSERT_TRUE(state.GetIntegerv(gl_const::kBlendSrc, &src));
    ASSERT_TRUE(state.GetIntegerv(gl_const::kBlendDst, &dst));
    EXPECT_EQ(static_cast<uint32_t>(src), gl_const::kOne);
    EXPECT_EQ(static_cast<uint32_t>(dst), gl_const::kZero);

    state.BlendFunc(gl_const::kSrcAlpha, gl_const::kOneMinusSrcAlpha);
    ASSERT_TRUE(state.GetIntegerv(gl_const::kBlendSrc, &src));
    ASSERT_TRUE(state.GetIntegerv(gl_const::kBlendDst, &dst));
    EXPECT_EQ(static_cast<uint32_t>(src), gl_const::kSrcAlpha);
    EXPECT_EQ(static_cast<uint32_t>(dst), gl_const::kOneMinusSrcAlpha);

    int32_t clampedW = -1;
    int32_t clampedH = -1;
    state.Scissor(12, 34, -50, 240, &clampedW, &clampedH);
    EXPECT_EQ(clampedW, 0);
    EXPECT_EQ(clampedH, 240);

    int32_t box[4]{-1, -1, -1, -1};
    ASSERT_TRUE(state.GetIntegerv(gl_const::kScissorBox, box));
    EXPECT_EQ(box[0], 12);
    EXPECT_EQ(box[1], 34);
    EXPECT_EQ(box[2], 0);
    EXPECT_EQ(box[3], 240);
}

} // namespace
