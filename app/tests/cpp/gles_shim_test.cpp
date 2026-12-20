#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <limits>
#include <unordered_set>

#include "bridge/gles_shim/gles_enums.h"
#include "bridge/gles_shim/gles_state_machine.h"
#include "bridge/gles_shim/gles_symbol_table.h"
#include "bridge/gles_shim/gles_texture_preprocess.h"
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

TEST(GlesStateMachineTest, TexImage2DAndDeleteTexturesTrackAlphaTexture) {
    GlesStateMachine state;

    static const float kTexCoords[8] = {0, 0, 1, 0, 0, 1, 1, 1};
    state.SetCapability(gl_const::kTexture2D, true);
    state.EnableClientState(gl_const::kTextureCoordArray);
    state.TexCoordPointer(2, gl_const::kFloat, 0, kTexCoords);

    state.ActiveTexture(gl_const::kTexture0);
    state.BindTexture(gl_const::kTexture2D, 42);
    state.TexImage2D(gl_const::kTexture2D, 0, gl_const::kAlpha, 256, 128, gl_const::kAlpha);

    DrawStateSnapshot snap = state.BuildDrawState();
    EXPECT_TRUE(snap.textureIsAlpha);
    EXPECT_EQ(snap.textureMeta.width, 256);
    EXPECT_EQ(snap.textureMeta.height, 128);
    EXPECT_EQ(snap.textureMeta.format, gl_const::kAlpha);
    EXPECT_EQ(snap.textureMeta.subImageUpdateCount, 0u);

    // Mip levels > 0 must not alter level-0 base format or dimensions tracking.
    state.TexImage2D(gl_const::kTexture2D, 1, gl_const::kRgba, 128, 64, gl_const::kRgba);
    snap = state.BuildDrawState();
    EXPECT_TRUE(snap.textureIsAlpha);
    EXPECT_EQ(snap.textureMeta.width, 256);
    EXPECT_EQ(snap.textureMeta.height, 128);

    // Level 0 re-upload with RGBA clears alpha-only flag and updates dimensions.
    state.TexImage2D(gl_const::kTexture2D, 0, gl_const::kRgba, 640, 360, gl_const::kRgba);
    snap = state.BuildDrawState();
    EXPECT_FALSE(snap.textureIsAlpha);
    EXPECT_EQ(snap.textureMeta.width, 640);
    EXPECT_EQ(snap.textureMeta.height, 360);
    EXPECT_EQ(snap.textureMeta.format, gl_const::kRgba);

    // Deleting texture removes cached metadata even if ID is reused later.
    state.TexImage2D(gl_const::kTexture2D, 0, gl_const::kAlpha, 128, 128, gl_const::kAlpha);
    EXPECT_TRUE(state.BuildDrawState().textureIsAlpha);
    const uint32_t texId = 42;
    state.DeleteTextures(1, &texId);
    snap = state.BuildDrawState();
    EXPECT_FALSE(snap.textureIsAlpha);
    EXPECT_EQ(snap.textureMeta.width, 0);
    EXPECT_EQ(snap.textureMeta.height, 0);
    EXPECT_EQ(snap.textureMeta.format, 0u);
    EXPECT_EQ(snap.textureMeta.subImageUpdateCount, 0u);
}

TEST(GlesStateMachineTest, BuildsDrawStateForMultiTextureUnit1AndPerUnitTexMatrix) {
    GlesStateMachine state;

    static const float kUv0[8] = {0, 0, 1, 0, 0, 1, 1, 1};
    static const float kUv1[8] = {0.2f, 0.2f, 0.8f, 0.2f, 0.2f, 0.8f, 0.8f, 0.8f};

    state.Viewport(10, 20, 1280, 720);

    state.ActiveTexture(gl_const::kTexture0);
    state.SetCapability(gl_const::kTexture2D, true);
    state.BindTexture(gl_const::kTexture2D, 10);
    state.TexImage2D(gl_const::kTexture2D, 0, gl_const::kRgba, 320, 240, gl_const::kRgba);
    state.TexSubImage2D(gl_const::kTexture2D, 0);
    state.TexEnvx(gl_const::kTextureEnv, gl_const::kTextureEnvMode, static_cast<int32_t>(gl_const::kReplace));
    state.ClientActiveTexture(gl_const::kTexture0);
    state.EnableClientState(gl_const::kTextureCoordArray);
    state.TexCoordPointer(2, gl_const::kFloat, 0, kUv0);

    state.MatrixMode(gl_const::kTexture);
    state.Scalex(FloatToFixed(2.0f), FloatToFixed(2.0f), FloatToFixed(1.0f));

    state.ActiveTexture(gl_const::kTexture1);
    state.SetCapability(gl_const::kTexture2D, true);
    state.BindTexture(gl_const::kTexture2D, 20);
    state.TexImage2D(gl_const::kTexture2D, 0, gl_const::kAlpha, 1024, 512, gl_const::kAlpha);
    state.TexSubImage2D(gl_const::kTexture2D, 0);
    state.TexSubImage2D(gl_const::kTexture2D, 0);
    state.TexEnvx(gl_const::kTextureEnv, gl_const::kTextureEnvMode, static_cast<int32_t>(gl_const::kModulate));
    state.ClientActiveTexture(gl_const::kTexture1);
    state.EnableClientState(gl_const::kTextureCoordArray);
    state.TexCoordPointer(2, gl_const::kFloat, 0, kUv1);

    const DrawStateSnapshot snap = state.BuildDrawState();
    EXPECT_EQ(snap.viewport[0], 10);
    EXPECT_EQ(snap.viewport[1], 20);
    EXPECT_EQ(snap.viewport[2], 1280);
    EXPECT_EQ(snap.viewport[3], 720);

    EXPECT_TRUE(snap.useTexture);
    EXPECT_FALSE(snap.textureIsAlpha);
    EXPECT_EQ(snap.boundTexture, 10u);
    EXPECT_EQ(snap.texEnvMode, gl_const::kReplace);
    EXPECT_EQ(snap.textureMeta.width, 320);
    EXPECT_EQ(snap.textureMeta.height, 240);
    EXPECT_EQ(snap.textureMeta.format, gl_const::kRgba);
    EXPECT_EQ(snap.textureMeta.subImageUpdateCount, 1u);
    EXPECT_FLOAT_EQ(snap.texMatrix.m[0], 2.0f);

    EXPECT_TRUE(snap.useTexture1);
    EXPECT_TRUE(snap.texture1IsAlpha);
    EXPECT_EQ(snap.boundTexture1, 20u);
    EXPECT_EQ(snap.texEnvMode1, gl_const::kModulate);
    EXPECT_EQ(snap.texture1Meta.width, 1024);
    EXPECT_EQ(snap.texture1Meta.height, 512);
    EXPECT_EQ(snap.texture1Meta.format, gl_const::kAlpha);
    EXPECT_EQ(snap.texture1Meta.subImageUpdateCount, 2u);
    EXPECT_EQ(snap.texCoordArray1.pointer, kUv1);
    EXPECT_FLOAT_EQ(snap.texMatrix1.m[0], 1.0f);

    const uint32_t deletedTex1 = 20;
    state.DeleteTextures(1, &deletedTex1);
    const DrawStateSnapshot afterDelete = state.BuildDrawState();
    EXPECT_FALSE(afterDelete.useTexture1);
    EXPECT_EQ(afterDelete.texture1Meta.width, 0);
    EXPECT_EQ(afterDelete.texture1Meta.subImageUpdateCount, 0u);
    // Unit 0 metadata remains unaffected.
    EXPECT_EQ(afterDelete.textureMeta.subImageUpdateCount, 1u);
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

TEST(GlesStateMachineTest, TracksTexSubImage2DCounterResetAndEdgeCases) {
    GlesStateMachine state;
    static const float kUv[8] = {0, 0, 1, 0, 0, 1, 1, 1};

    state.SetCapability(gl_const::kTexture2D, true);
    state.EnableClientState(gl_const::kTextureCoordArray);
    state.TexCoordPointer(2, gl_const::kFloat, 0, kUv);

    // Calling TexSubImage2D on an untracked texture ID does not fabricate bogus metadata.
    state.BindTexture(gl_const::kTexture2D, 99);
    state.TexSubImage2D(gl_const::kTexture2D, 0);
    DrawStateSnapshot snap = state.BuildDrawState();
    EXPECT_EQ(snap.textureMeta.width, 0);
    EXPECT_EQ(snap.textureMeta.height, 0);
    EXPECT_EQ(snap.textureMeta.subImageUpdateCount, 0u);

    // Negative dimensions clamp safely to 0.
    state.TexImage2D(gl_const::kTexture2D, 0, gl_const::kRgb, -16, 128, gl_const::kRgb);
    snap = state.BuildDrawState();
    EXPECT_EQ(snap.textureMeta.width, 0);
    EXPECT_EQ(snap.textureMeta.height, 128);
    EXPECT_EQ(snap.textureMeta.subImageUpdateCount, 0u);

    // Increment count on level-0 GL_TEXTURE_2D only; mip > 0 and non-2D targets are ignored.
    state.TexSubImage2D(gl_const::kTexture2D, 0);
    state.TexSubImage2D(gl_const::kTexture2D, 0);
    state.TexSubImage2D(gl_const::kTexture2D, 1);
    state.TexSubImage2D(0x0DE0 /* GL_TEXTURE_1D */, 0);
    EXPECT_EQ(state.BuildDrawState().textureMeta.subImageUpdateCount, 2u);

    // Level-0 TexImage2D resets subImageUpdateCount back to 0.
    state.TexImage2D(gl_const::kTexture2D, 0, gl_const::kRgb, 300, 200, gl_const::kRgb);
    snap = state.BuildDrawState();
    EXPECT_EQ(snap.textureMeta.width, 300);
    EXPECT_EQ(snap.textureMeta.height, 200);
    EXPECT_EQ(snap.textureMeta.subImageUpdateCount, 0u);

    // Deleting and reusing the texture ID starts fresh without stale metadata.
    state.TexSubImage2D(gl_const::kTexture2D, 0);
    EXPECT_EQ(state.BuildDrawState().textureMeta.subImageUpdateCount, 1u);
    const uint32_t texId = 99;
    state.DeleteTextures(1, &texId);
    state.BindTexture(gl_const::kTexture2D, 99);
    snap = state.BuildDrawState();
    EXPECT_EQ(snap.textureMeta.width, 0);
    EXPECT_EQ(snap.textureMeta.subImageUpdateCount, 0u);
}

TEST(GlesStateMachineTest, ComputesMatrixScaleWithPerAxisMinificationAndInvalidGuards) {
    const std::array<int32_t, 4> vp = {0, 0, 1200, 600};
    const auto mvp = inotia4::core::Mat4::Ortho(0.0f, 400.0f, 300.0f, 0.0f, -1.0f, 1.0f);
    const auto identity = inotia4::core::Mat4::Identity();

    const TextureScale s = ComputeTextureScaleFromMatrix(vp, mvp, identity, 512, 512);
    EXPECT_NEAR(s.x, 3.0f, 1e-4f);
    EXPECT_NEAR(s.y, 2.0f, 1e-4f);

    // Texture matrix scaling UVs by 2x halves screen-pixels-per-texel.
    const auto texScale2x = inotia4::core::Mat4::Scale(2.0f, 0.5f, 1.0f);
    const TextureScale sScaled = ComputeTextureScaleFromMatrix(vp, mvp, texScale2x, 512, 512);
    EXPECT_NEAR(sScaled.x, 1.5f, 1e-4f);
    EXPECT_NEAR(sScaled.y, 4.0f, 1e-4f);

    // Non-uniform viewport: X magnified (2.0), Y minified (0.5) -> clamped to (2.0, 1.0).
    const std::array<int32_t, 4> wideShortVp = {0, 0, 800, 150};
    const TextureScale mixed = ComputeTextureScaleFromMatrix(wideShortVp, mvp, identity, 512, 512);
    EXPECT_NEAR(mixed.x, 2.0f, 1e-4f);
    EXPECT_NEAR(mixed.y, 0.5f, 1e-4f);
    const TextureScale clampedMixed = ClampSharpBilinearScale(mixed);
    EXPECT_FLOAT_EQ(clampedMixed.x, 2.0f);
    EXPECT_FLOAT_EQ(clampedMixed.y, 1.0f);

    // Exact 1.0 boundary and sub-1.0 minification degrade cleanly to 1.0.
    const TextureScale clampedMin = ClampSharpBilinearScale(TextureScale{1.0f, 0.25f});
    EXPECT_FLOAT_EQ(clampedMin.x, 1.0f);
    EXPECT_FLOAT_EQ(clampedMin.y, 1.0f);

    // Invalid viewport or texture dimensions return safe {1, 1}.
    EXPECT_FLOAT_EQ(ComputeTextureScaleFromMatrix({0, 0, 0, 600}, mvp, identity, 512, 512).x, 1.0f);
    EXPECT_FLOAT_EQ(ComputeTextureScaleFromMatrix(vp, mvp, identity, 0, 512).y, 1.0f);
    EXPECT_FLOAT_EQ(ComputeTextureScaleFromMatrix(vp, mvp, identity, 512, -1).x, 1.0f);
}

TEST(GlesStateMachineTest, ComputesDrawScaleFromGeometryForStretchShrinkFlipRotateAndIndexed) {
    GlesStateMachine state;
    state.Viewport(0, 0, 1000, 500);
    state.MatrixMode(gl_const::kProjection);
    state.LoadIdentity();
    state.Orthox(0, FloatToFixed(500.0f), FloatToFixed(250.0f), 0, FloatToFixed(-1.0f), FloatToFixed(1.0f));

    state.ActiveTexture(gl_const::kTexture0);
    state.SetCapability(gl_const::kTexture2D, true);
    state.BindTexture(gl_const::kTexture2D, 1);
    state.TexImage2D(gl_const::kTexture2D, 0, gl_const::kRgba, 200, 100, gl_const::kRgba);
    state.EnableClientState(gl_const::kVertexArray);
    state.ClientActiveTexture(gl_const::kTexture0);
    state.EnableClientState(gl_const::kTextureCoordArray);

    // 1. Stretched quad: 100x50 logic (=200x100 px) sampling 20x25 texels -> scale (10, 4).
    const float quadPos[8] = {0, 0, 100, 0, 0, 50, 100, 50};
    const float quadUv[8] = {0.0f, 0.0f, 0.1f, 0.0f, 0.0f, 0.25f, 0.1f, 0.25f};
    state.VertexPointer(2, gl_const::kFloat, 0, quadPos);
    state.TexCoordPointer(2, gl_const::kFloat, 0, quadUv);
    DrawStateSnapshot snap = state.BuildDrawState();
    TextureScale s = ComputeDrawTextureScale(snap, 0, gl_const::kTriangleStrip, 0, 4);
    EXPECT_NEAR(s.x, 10.0f, 1e-3f);
    EXPECT_NEAR(s.y, 4.0f, 1e-3f);

    // 2. Shrunk icon inside magnified UI ortho: 40x20 logic (=80x40 px) sampling full 200x100 texels
    //    -> true scale is (0.4, 0.4) <= 1.0 even though MVP scale is 2.0!
    const float shrunkPos[8] = {0, 0, 40, 0, 0, 20, 40, 20};
    const float fullUv[8] = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f};
    state.VertexPointer(2, gl_const::kFloat, 0, shrunkPos);
    state.TexCoordPointer(2, gl_const::kFloat, 0, fullUv);
    snap = state.BuildDrawState();
    s = ComputeDrawTextureScale(snap, 0, gl_const::kTriangleStrip, 0, 4);
    EXPECT_NEAR(s.x, 0.4f, 1e-3f);
    EXPECT_NEAR(s.y, 0.4f, 1e-3f);
    EXPECT_FLOAT_EQ(ClampSharpBilinearScale(s).x, 1.0f);
    EXPECT_FLOAT_EQ(ClampSharpBilinearScale(s).y, 1.0f);

    // 3. Atlas half-pixel inset UV: (srcX + 0.5)/texW .. (srcX + srcW - 0.5)/texW
    //    srcW = 50 -> span = 49 texels mapped onto 49*2 = 98 px -> scale = 2.0.
    const float insetPos[8] = {0, 0, 49, 0, 0, 19, 49, 19};
    const float insetUv[8] = {
        10.5f / 200.0f, 20.5f / 100.0f,
        59.5f / 200.0f, 20.5f / 100.0f,
        10.5f / 200.0f, 39.5f / 100.0f,
        59.5f / 200.0f, 39.5f / 100.0f,
    };
    state.VertexPointer(2, gl_const::kFloat, 0, insetPos);
    state.TexCoordPointer(2, gl_const::kFloat, 0, insetUv);
    snap = state.BuildDrawState();
    s = ComputeDrawTextureScale(snap, 0, gl_const::kTriangleStrip, 0, 4);
    EXPECT_NEAR(s.x, 2.0f, 1e-3f);
    EXPECT_NEAR(s.y, 2.0f, 1e-3f);

    // 4. Horizontally flipped UV still yields positive magnification factor.
    const float flippedUv[8] = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    state.VertexPointer(2, gl_const::kFloat, 0, quadPos);
    state.TexCoordPointer(2, gl_const::kFloat, 0, flippedUv);
    snap = state.BuildDrawState();
    s = ComputeDrawTextureScale(snap, 0, gl_const::kTriangleStrip, 0, 4);
    EXPECT_NEAR(s.x, 1.0f, 1e-3f);
    EXPECT_NEAR(s.y, 1.0f, 1e-3f);

    // 5. Rotated 90-degree sprite: length of dS/dU and dS/dV stays rotation-invariant.
    const float rotPos[8] = {0, 0, 0, 100, -50, 0, -50, 100};
    state.VertexPointer(2, gl_const::kFloat, 0, rotPos);
    state.TexCoordPointer(2, gl_const::kFloat, 0, quadUv);
    snap = state.BuildDrawState();
    s = ComputeDrawTextureScale(snap, 0, gl_const::kTriangleStrip, 0, 4);
    EXPECT_NEAR(s.x, 10.0f, 1e-3f);
    EXPECT_NEAR(s.y, 4.0f, 1e-3f);

    // 6. Degenerate first triangle skipped; uses second valid triangle in GL_TRIANGLES.
    const float degenPos[12] = {
        0, 0, 0, 0, 0, 0,
        0, 0, 100, 0, 0, 50,
    };
    const float degenUv[12] = {
        0, 0, 0, 0, 0, 0,
        0, 0, 0.1f, 0, 0, 0.25f,
    };
    state.VertexPointer(2, gl_const::kFloat, 0, degenPos);
    state.TexCoordPointer(2, gl_const::kFloat, 0, degenUv);
    snap = state.BuildDrawState();
    s = ComputeDrawTextureScale(snap, 0, gl_const::kTriangles, 0, 6);
    EXPECT_NEAR(s.x, 10.0f, 1e-3f);
    EXPECT_NEAR(s.y, 4.0f, 1e-3f);

    // 7. Indexed GL_UNSIGNED_SHORT draw call and fallback for GL_POINTS.
    const std::array<uint16_t, 6> indices = {3, 4, 5, 3, 4, 5};
    s = ComputeDrawTextureScale(
        snap, 0, gl_const::kTriangles, 0, 6, indices.data(), gl_const::kUnsignedShort, 6);
    EXPECT_NEAR(s.x, 10.0f, 1e-3f);
    EXPECT_NEAR(s.y, 4.0f, 1e-3f);

    const TextureScale fallback = ComputeDrawTextureScale(snap, 0, gl_const::kPoints, 0, 1);
    EXPECT_NEAR(fallback.x, 2.0f, 1e-3f);
    EXPECT_NEAR(fallback.y, 2.0f, 1e-3f);

    // 8. Independent scale calculation on texture unit 1 with GL_FIXED attributes.
    state.ActiveTexture(gl_const::kTexture1);
    state.SetCapability(gl_const::kTexture2D, true);
    state.BindTexture(gl_const::kTexture2D, 2);
    state.TexImage2D(gl_const::kTexture2D, 0, gl_const::kRgb, 50, 50, gl_const::kRgb);
    state.ClientActiveTexture(gl_const::kTexture1);
    state.EnableClientState(gl_const::kTextureCoordArray);
    const std::array<int32_t, 8> posFixed = {
        0, 0,
        FloatToFixed(100.0f), 0,
        0, FloatToFixed(100.0f),
        FloatToFixed(100.0f), FloatToFixed(100.0f),
    };
    const std::array<int32_t, 8> uv1Fixed = {
        0, 0,
        FloatToFixed(1.0f), 0,
        0, FloatToFixed(1.0f),
        FloatToFixed(1.0f), FloatToFixed(1.0f),
    };
    state.VertexPointer(2, gl_const::kFixed, 0, posFixed.data());
    state.TexCoordPointer(2, gl_const::kFixed, 0, uv1Fixed.data());
    snap = state.BuildDrawState();
    const TextureScale s1 = ComputeDrawTextureScale(snap, 1, gl_const::kTriangleStrip, 0, 4);
    EXPECT_NEAR(s1.x, 4.0f, 1e-3f);
    EXPECT_NEAR(s1.y, 4.0f, 1e-3f);
}

TEST(GlesStateMachineTest, HandlesVertexStartStrideFanIndexTypesAndClipWFailure) {
    GlesStateMachine state;
    state.Viewport(0, 0, 1000, 500);
    state.MatrixMode(gl_const::kProjection);
    state.LoadIdentity();
    state.Orthox(0, FloatToFixed(500.0f), FloatToFixed(250.0f), 0, FloatToFixed(-1.0f), FloatToFixed(1.0f));

    state.ActiveTexture(gl_const::kTexture0);
    state.SetCapability(gl_const::kTexture2D, true);
    state.BindTexture(gl_const::kTexture2D, 3);
    state.TexImage2D(gl_const::kTexture2D, 0, gl_const::kRgba, 200, 100, gl_const::kRgba);
    state.EnableClientState(gl_const::kVertexArray);
    state.ClientActiveTexture(gl_const::kTexture0);
    state.EnableClientState(gl_const::kTextureCoordArray);

    // Interleaved [x, y, tag, u, v] -> stride = 20 bytes.
    // First 3 vertices form a triangle with clip.w == 0 (invalid under custom MVP);
    // vertices 3..5 form a valid quad corner mapping 20x25 texels to 100x50 logic (=200x100 px).
    struct Interleaved {
        float x;
        float y;
        uint32_t tag;
        float u;
        float v;
    };
    const std::array<Interleaved, 6> verts = {{
        {0.0f, 0.0f, 0u, 0.0f, 0.0f},
        {50.0f, 0.0f, 0u, 0.5f, 0.0f},
        {0.0f, 50.0f, 0u, 0.0f, 0.5f},
        {0.0f, 0.0f, 1u, 0.0f, 0.0f},
        {100.0f, 0.0f, 1u, 0.1f, 0.0f},
        {0.0f, 50.0f, 1u, 0.0f, 0.25f},
    }};
    state.VertexPointer(2, gl_const::kFloat, static_cast<int32_t>(sizeof(Interleaved)), &verts[0].x);
    state.TexCoordPointer(2, gl_const::kFloat, static_cast<int32_t>(sizeof(Interleaved)), &verts[0].u);
    DrawStateSnapshot snap = state.BuildDrawState();

    // 1. vertexStart > 0 with non-zero stride.
    TextureScale s = ComputeDrawTextureScale(snap, 0, gl_const::kTriangles, 3, 3);
    EXPECT_NEAR(s.x, 10.0f, 1e-3f);
    EXPECT_NEAR(s.y, 4.0f, 1e-3f);

    // 2. GL_TRIANGLE_FAN.
    s = ComputeDrawTextureScale(snap, 0, gl_const::kTriangleFan, 3, 3);
    EXPECT_NEAR(s.x, 10.0f, 1e-3f);
    EXPECT_NEAR(s.y, 4.0f, 1e-3f);

    // 3. GL_UNSIGNED_BYTE and GL_UNSIGNED_INT indices.
    const std::array<uint8_t, 3> idxU8 = {3, 4, 5};
    s = ComputeDrawTextureScale(
        snap, 0, gl_const::kTriangles, 0, 6, idxU8.data(), gl_const::kUnsignedByte, 3);
    EXPECT_NEAR(s.x, 10.0f, 1e-3f);
    EXPECT_NEAR(s.y, 4.0f, 1e-3f);

    const std::array<uint32_t, 3> idxU32 = {3, 4, 5};
    s = ComputeDrawTextureScale(
        snap, 0, gl_const::kTriangles, 0, 6, idxU32.data(), gl_const::kUnsignedInt, 3);
    EXPECT_NEAR(s.x, 10.0f, 1e-3f);
    EXPECT_NEAR(s.y, 4.0f, 1e-3f);

    // 4. Unknown indexType falls back cleanly to matrix estimate (2.0, 2.0).
    s = ComputeDrawTextureScale(
        snap, 0, gl_const::kTriangles, 0, 6, idxU32.data(), 0xFFFFu, 3);
    EXPECT_NEAR(s.x, 2.0f, 1e-3f);
    EXPECT_NEAR(s.y, 2.0f, 1e-3f);

    // 5. Invalid clip.w == 0 on first triangle continues to second valid triangle.
    const float badPos4[12] = {
        0.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    const float goodPos4[12] = {
        0.0f, 0.0f, 0.0f, 1.0f,
        100.0f, 0.0f, 0.0f, 1.0f,
        0.0f, 50.0f, 0.0f, 1.0f,
    };
    std::array<float, 24> pos4{};
    std::copy(std::begin(badPos4), std::end(badPos4), pos4.begin());
    std::copy(std::begin(goodPos4), std::end(goodPos4), pos4.begin() + 12);
    const std::array<float, 12> uv6 = {
        0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 0.1f, 0.0f, 0.0f, 0.25f,
    };
    state.VertexPointer(4, gl_const::kFloat, 0, pos4.data());
    state.TexCoordPointer(2, gl_const::kFloat, 0, uv6.data());
    snap = state.BuildDrawState();
    s = ComputeDrawTextureScale(snap, 0, gl_const::kTriangles, 0, 6);
    EXPECT_NEAR(s.x, 10.0f, 1e-3f);
    EXPECT_NEAR(s.y, 4.0f, 1e-3f);
}

TEST(GlesFilterPolicyTest, MapsFilterModesAndFallsBackOnEs2) {
    EXPECT_TRUE(IsValidTextureFilterMode(static_cast<int32_t>(TextureFilterMode::kLinear)));
    EXPECT_TRUE(IsValidTextureFilterMode(static_cast<int32_t>(TextureFilterMode::kSharpBilinear)));
    EXPECT_TRUE(IsValidTextureFilterMode(static_cast<int32_t>(TextureFilterMode::kMmpx)));
    EXPECT_TRUE(IsValidTextureFilterMode(static_cast<int32_t>(TextureFilterMode::kFsr)));
    EXPECT_FALSE(IsValidTextureFilterMode(-1));
    EXPECT_FALSE(IsValidTextureFilterMode(4));

    EXPECT_EQ(ClampTextureFilterMode(-5), TextureFilterMode::kSharpBilinear);
    EXPECT_EQ(ClampTextureFilterMode(99), TextureFilterMode::kSharpBilinear);
    EXPECT_EQ(ClampTextureFilterMode(2), TextureFilterMode::kMmpx);
    EXPECT_EQ(ClampTextureFilterMode(3), TextureFilterMode::kFsr);

    // ES 3.0 preserves all four requested filter modes.
    EXPECT_EQ(ResolveEffectiveFilterMode(TextureFilterMode::kLinear, 3), TextureFilterMode::kLinear);
    EXPECT_EQ(ResolveEffectiveFilterMode(TextureFilterMode::kSharpBilinear, 3), TextureFilterMode::kSharpBilinear);
    EXPECT_EQ(ResolveEffectiveFilterMode(TextureFilterMode::kMmpx, 3), TextureFilterMode::kMmpx);
    EXPECT_EQ(ResolveEffectiveFilterMode(TextureFilterMode::kFsr, 3), TextureFilterMode::kFsr);

    // ES 2.0 (or uninitialized <= 2) safely falls back MMPX / FSR 1.0 to Sharp-Bilinear.
    EXPECT_EQ(ResolveEffectiveFilterMode(TextureFilterMode::kLinear, 2), TextureFilterMode::kLinear);
    EXPECT_EQ(ResolveEffectiveFilterMode(TextureFilterMode::kSharpBilinear, 2), TextureFilterMode::kSharpBilinear);
    EXPECT_EQ(ResolveEffectiveFilterMode(TextureFilterMode::kMmpx, 2), TextureFilterMode::kSharpBilinear);
    EXPECT_EQ(ResolveEffectiveFilterMode(TextureFilterMode::kFsr, 2), TextureFilterMode::kSharpBilinear);
    EXPECT_EQ(ResolveEffectiveFilterMode(TextureFilterMode::kFsr, 0), TextureFilterMode::kSharpBilinear);

    EXPECT_STREQ(TextureFilterModeName(TextureFilterMode::kLinear), "GL_LINEAR");
    EXPECT_STREQ(TextureFilterModeName(TextureFilterMode::kSharpBilinear), "Sharp-Bilinear");
    EXPECT_STREQ(TextureFilterModeName(TextureFilterMode::kMmpx), "MMPX");
    EXPECT_STREQ(TextureFilterModeName(TextureFilterMode::kFsr), "FSR 1.0");
}

TEST(GlesFilterPolicyTest, ClassifiesWorldLayerDynamicallyWithoutFixedSizes) {
    auto setupQuadState = [](
        GlesStateMachine* state,
        int32_t vpW,
        int32_t vpH,
        int32_t texW,
        int32_t texH,
        uint32_t format,
        uint32_t subImageUpdates,
        const float* pos8,
        const float* uv8) {
        *state = GlesStateMachine{};
        state->Viewport(0, 0, vpW, vpH);
        state->MatrixMode(gl_const::kProjection);
        state->LoadIdentity();
        state->Orthox(0, FloatToFixed(static_cast<float>(vpW)), FloatToFixed(static_cast<float>(vpH)), 0,
                      FloatToFixed(-1.0f), FloatToFixed(1.0f));
        state->MatrixMode(gl_const::kModelview);
        state->LoadIdentity();
        state->ActiveTexture(gl_const::kTexture0);
        state->SetCapability(gl_const::kTexture2D, true);
        state->BindTexture(gl_const::kTexture2D, 7);
        state->TexImage2D(gl_const::kTexture2D, 0, static_cast<int32_t>(format), texW, texH, format);
        for (uint32_t i = 0; i < subImageUpdates; ++i) {
            state->TexSubImage2D(gl_const::kTexture2D, 0);
        }
        state->EnableClientState(gl_const::kVertexArray);
        state->ClientActiveTexture(gl_const::kTexture0);
        state->EnableClientState(gl_const::kTextureCoordArray);
        state->VertexPointer(2, gl_const::kFloat, 0, pos8);
        state->TexCoordPointer(2, gl_const::kFloat, 0, uv8);
    };

    GlesStateMachine state;
    const float fullVpPos[8] = {0, 0, 2400, 0, 0, 1080, 2400, 1080};
    const float subUv[8] = {0.0f, 0.0f, 0.75f, 0.0f, 0.0f, 0.625f, 0.75f, 0.625f};

    // 1. Dynamic non-alpha fullscreen world layer with arbitrary non-512x512 dimensions -> ACCEPTED.
    setupQuadState(&state, 2400, 1080, 640, 400, gl_const::kRgba, kWorldLayerMinSubImageUpdates,
                   fullVpPos, subUv);
    WorldLayerDrawInfo info = EvaluateWorldLayerDraw(
        state.BuildDrawState(), gl_const::kTriangleStrip, 0, 4);
    EXPECT_TRUE(info.isWorldLayer);
    EXPECT_NEAR(info.coverWidth, 1.0f, 1e-4f);
    EXPECT_NEAR(info.coverHeight, 1.0f, 1e-4f);
    EXPECT_NEAR(info.uvMaxX, 0.75f, 1e-4f);
    EXPECT_NEAR(info.uvMaxY, 0.625f, 1e-4f);
    EXPECT_EQ(info.clipMinX, 0);
    EXPECT_EQ(info.clipMinY, 0);
    EXPECT_EQ(info.clipMaxX, 2399);
    EXPECT_EQ(info.clipMaxY, 1079);

    // 2. Letterboxed / pillarboxed world layer on ultrawide viewport (arbitrary 70% width x 100% height) -> ACCEPTED.
    const float pillarPos[8] = {360, 0, 2040, 0, 360, 1080, 2040, 1080};
    setupQuadState(&state, 2400, 1080, 377, 233, gl_const::kRgb, 12, pillarPos, subUv);
    info = EvaluateWorldLayerDraw(state.BuildDrawState(), gl_const::kTriangleStrip, 0, 4);
    EXPECT_TRUE(info.isWorldLayer);
    EXPECT_NEAR(info.coverWidth, 0.7f, 1e-3f);
    EXPECT_NEAR(info.coverHeight, 1.0f, 1e-3f);
    EXPECT_NEAR(info.coverArea, 0.7f, 1e-3f);
    EXPECT_EQ(info.clipMinX, 360);
    EXPECT_EQ(info.clipMaxX, 2039);

    // 3. GL_ALPHA vector font texture (even dynamic + fullscreen) -> NEVER enters MMPX/FSR.
    setupQuadState(&state, 2400, 1080, 512, 256, gl_const::kAlpha, 100, fullVpPos, subUv);
    info = EvaluateWorldLayerDraw(state.BuildDrawState(), gl_const::kTriangleStrip, 0, 4);
    EXPECT_FALSE(info.isWorldLayer);

    // 4. Static UI atlas (subImageUpdateCount == 0, fullscreen) -> REJECTED.
    setupQuadState(&state, 2400, 1080, 1024, 1024, gl_const::kRgba, 0, fullVpPos, subUv);
    info = EvaluateWorldLayerDraw(state.BuildDrawState(), gl_const::kTriangleStrip, 0, 4);
    EXPECT_FALSE(info.isWorldLayer);

    // 5. High-frequency dynamic small widget / minimap -> REJECTED.
    const float smallPos[8] = {0, 0, 320, 0, 0, 240, 320, 240};
    setupQuadState(&state, 2400, 1080, 160, 120, gl_const::kRgba, 50, smallPos, subUv);
    info = EvaluateWorldLayerDraw(state.BuildDrawState(), gl_const::kTriangleStrip, 0, 4);
    EXPECT_FALSE(info.isWorldLayer);

    // 6. Full-width thin banner/strip (100% width x 10% height) -> REJECTED.
    const float stripPos[8] = {0, 0, 2400, 0, 0, 108, 2400, 108};
    setupQuadState(&state, 2400, 1080, 320, 32, gl_const::kRgba, 50, stripPos, subUv);
    info = EvaluateWorldLayerDraw(state.BuildDrawState(), gl_const::kTriangleStrip, 0, 4);
    EXPECT_FALSE(info.isWorldLayer);

    // 7. Minified dynamic fullscreen texture (tex > viewport) -> REJECTED.
    const float smallVpPos[8] = {0, 0, 400, 0, 0, 300, 400, 300};
    const float fullUv[8] = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f};
    setupQuadState(&state, 400, 300, 1200, 900, gl_const::kRgba, 20, smallVpPos, fullUv);
    info = EvaluateWorldLayerDraw(state.BuildDrawState(), gl_const::kTriangleStrip, 0, 4);
    EXPECT_FALSE(info.isWorldLayer);

    // 8. Indexed 6-index quad draw with multi-texture unit 1 disabled -> ACCEPTED;
    //    enabling unit 1 with a uniform 1x1 non-alpha tint texture -> ACCEPTED (preserved in composite);
    //    enabling unit 1 with a real secondary texture (> 1x1) or GL_ALPHA -> REJECTED.
    const std::array<uint16_t, 6> quadIndices = {0, 1, 2, 2, 1, 3};
    setupQuadState(&state, 2400, 1080, 640, 400, gl_const::kRgba, 10, fullVpPos, subUv);
    info = EvaluateWorldLayerDraw(
        state.BuildDrawState(), gl_const::kTriangles, 0, 4,
        quadIndices.data(), gl_const::kUnsignedShort, 6);
    EXPECT_TRUE(info.isWorldLayer);

    state.ActiveTexture(gl_const::kTexture1);
    state.SetCapability(gl_const::kTexture2D, true);
    state.BindTexture(gl_const::kTexture2D, 9);
    state.TexImage2D(gl_const::kTexture2D, 0, gl_const::kRgba, 1, 1, gl_const::kRgba);
    state.ClientActiveTexture(gl_const::kTexture1);
    state.EnableClientState(gl_const::kTextureCoordArray);
    state.TexCoordPointer(2, gl_const::kFloat, 0, subUv);
    info = EvaluateWorldLayerDraw(
        state.BuildDrawState(), gl_const::kTriangles, 0, 4,
        quadIndices.data(), gl_const::kUnsignedShort, 6);
    EXPECT_TRUE(info.isWorldLayer);

    state.TexImage2D(gl_const::kTexture2D, 0, gl_const::kAlpha, 1, 1, gl_const::kAlpha);
    info = EvaluateWorldLayerDraw(
        state.BuildDrawState(), gl_const::kTriangles, 0, 4,
        quadIndices.data(), gl_const::kUnsignedShort, 6);
    EXPECT_FALSE(info.isWorldLayer);

    state.TexImage2D(gl_const::kTexture2D, 0, gl_const::kRgba, 256, 256, gl_const::kRgba);
    info = EvaluateWorldLayerDraw(
        state.BuildDrawState(), gl_const::kTriangles, 0, 4,
        quadIndices.data(), gl_const::kUnsignedShort, 6);
    EXPECT_FALSE(info.isWorldLayer);
}

TEST(GlesFilterPolicyTest, ComputesDynamicFboSizesAndRebuildGuards) {
    // 2x MMPX tracks arbitrary source texture dimensions dynamically.
    const FboDimensions mmpx1 = ComputeMmpxFboSize(320, 240);
    EXPECT_TRUE(mmpx1.IsValid());
    EXPECT_EQ(mmpx1.width, 640);
    EXPECT_EQ(mmpx1.height, 480);

    const FboDimensions mmpx2 = ComputeMmpxFboSize(640, 360, 4096);
    EXPECT_TRUE(mmpx2.IsValid());
    EXPECT_EQ(mmpx2.width, 1280);
    EXPECT_EQ(mmpx2.height, 720);

    // Invalid, overflow, or over-limit MMPX sizes safely return {0, 0}.
    EXPECT_FALSE(ComputeMmpxFboSize(0, 240).IsValid());
    EXPECT_FALSE(ComputeMmpxFboSize(320, -1).IsValid());
    EXPECT_FALSE(ComputeMmpxFboSize(std::numeric_limits<int32_t>::max(), 64).IsValid());
    EXPECT_FALSE(ComputeMmpxFboSize(2048, 2048, 2048).IsValid());

    // FSR follows arbitrary viewport dimensions (foldable/tablet/phone/freeform window).
    const FboDimensions fsrPhone = ComputeFsrFboSize(2848, 1320, 8192);
    EXPECT_TRUE(fsrPhone.IsValid());
    EXPECT_EQ(fsrPhone.width, 2848);
    EXPECT_EQ(fsrPhone.height, 1320);

    const FboDimensions fsrSquare = ComputeFsrFboSize(1800, 1800, 8192);
    EXPECT_TRUE(fsrSquare.IsValid());
    EXPECT_EQ(fsrSquare.width, 1800);
    EXPECT_EQ(fsrSquare.height, 1800);

    EXPECT_FALSE(ComputeFsrFboSize(0, 1080).IsValid());
    EXPECT_FALSE(ComputeFsrFboSize(1920, -10).IsValid());
    EXPECT_FALSE(ComputeFsrFboSize(8192, 4096, 4096).IsValid());

    // Rebuild decision: unchanged size does NOT rebuild; changed valid size DOES; invalid does NOT.
    EXPECT_FALSE(NeedsFboRebuild(mmpx1, mmpx1));
    EXPECT_TRUE(NeedsFboRebuild(FboDimensions{}, mmpx1));
    EXPECT_TRUE(NeedsFboRebuild(mmpx1, mmpx2));
    EXPECT_TRUE(NeedsFboRebuild(fsrPhone, fsrSquare));
    EXPECT_FALSE(NeedsFboRebuild(fsrPhone, FboDimensions{}));
    EXPECT_FALSE(NeedsFboRebuild(FboDimensions{}, FboDimensions{}));
}

TEST(GlesTexturePreprocessTest, ShouldDilateOnlyInitialBoundedStaticRgbaUploads) {
    uint8_t dummy[16]{};

    EXPECT_TRUE(ShouldDilateStaticRgbaUpload(
        gl_const::kTexture2D, 0, 0, 0, 512, 512,
        gl_const::kRgba, gl_const::kUnsignedByte, dummy, 0));
    EXPECT_TRUE(ShouldDilateStaticRgbaUpload(
        gl_const::kTexture2D, 0, 0, 0, 2048, 2048,
        gl_const::kRgba, gl_const::kUnsignedByte, dummy, 0));

    // GL_ALPHA fonts, GL_RGB world layer, and non-UNSIGNED_BYTE types excluded.
    EXPECT_FALSE(ShouldDilateStaticRgbaUpload(
        gl_const::kTexture2D, 0, 0, 0, 512, 512,
        gl_const::kAlpha, gl_const::kUnsignedByte, dummy, 0));
    EXPECT_FALSE(ShouldDilateStaticRgbaUpload(
        gl_const::kTexture2D, 0, 0, 0, 512, 512,
        gl_const::kRgb, gl_const::kUnsignedByte, dummy, 0));
    EXPECT_FALSE(ShouldDilateStaticRgbaUpload(
        gl_const::kTexture2D, 0, 0, 0, 512, 512,
        gl_const::kRgba, gl_const::kUnsignedShort, dummy, 0));

    // 1x1 uniform tints, oversized atlases, non-zero offsets, repeated updates,
    // mip levels, null pixels, and invalid GL max texture size excluded.
    EXPECT_FALSE(ShouldDilateStaticRgbaUpload(
        gl_const::kTexture2D, 0, 0, 0, 1, 1,
        gl_const::kRgba, gl_const::kUnsignedByte, dummy, 0));
    EXPECT_FALSE(ShouldDilateStaticRgbaUpload(
        gl_const::kTexture2D, 0, 0, 0, kMaxPreprocessTextureSize + 1, 512,
        gl_const::kRgba, gl_const::kUnsignedByte, dummy, 0));
    EXPECT_FALSE(ShouldDilateStaticRgbaUpload(
        gl_const::kTexture2D, 0, 0, 0, 1024, 1024,
        gl_const::kRgba, gl_const::kUnsignedByte, dummy, 0, 512));
    EXPECT_FALSE(ShouldDilateStaticRgbaUpload(
        gl_const::kTexture2D, 0, 4, 0, 512, 512,
        gl_const::kRgba, gl_const::kUnsignedByte, dummy, 0));
    EXPECT_FALSE(ShouldDilateStaticRgbaUpload(
        gl_const::kTexture2D, 0, 0, 0, 512, 512,
        gl_const::kRgba, gl_const::kUnsignedByte, dummy, 1));
    EXPECT_FALSE(ShouldDilateStaticRgbaUpload(
        gl_const::kTexture2D, 1, 0, 0, 512, 512,
        gl_const::kRgba, gl_const::kUnsignedByte, dummy, 0));
    EXPECT_FALSE(ShouldDilateStaticRgbaUpload(
        gl_const::kTexture2D, 0, 0, 0, 512, 512,
        gl_const::kRgba, gl_const::kUnsignedByte, nullptr, 0));
    EXPECT_FALSE(ShouldDilateStaticRgbaUpload(
        0x8515 /* GL_TEXTURE_CUBE_MAP_POSITIVE_X */, 0, 0, 0, 512, 512,
        gl_const::kRgba, gl_const::kUnsignedByte, dummy, 0));
}

TEST(GlesTexturePreprocessTest, DilatesZeroRgbAndStaleRgbEdgesWithoutModifyingAlpha) {
    // 5x5 image: single opaque red pixel at center (2, 2), surrounded by
    // transparent black pixels (0,0,0,0) and one stale magenta pixel (255,0,255,0)
    // at (2, 1). With iterations=1 only the 8 immediate neighbors should change.
    constexpr int32_t kW = 5;
    constexpr int32_t kH = 5;
    std::vector<uint8_t> img(kW * kH * 4, 0);
    auto setPx = [&](int32_t x, int32_t y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        const size_t off = (static_cast<size_t>(y) * kW + static_cast<size_t>(x)) * 4U;
        img[off + 0] = r;
        img[off + 1] = g;
        img[off + 2] = b;
        img[off + 3] = a;
    };
    setPx(2, 2, 200, 60, 40, 255);
    setPx(2, 1, 255, 0, 255, 0); // stale hidden RGB in transparent pixel

    const std::vector<uint8_t> original = img;
    ASSERT_TRUE(HasDilatableTransparentEdge(img.data(), kW, kH));

    const size_t filled = DilateRgbaTransparentEdges(img.data(), kW, kH, 1);
    EXPECT_EQ(filled, 8U);

    // Every single alpha byte must remain strictly identical.
    for (size_t i = 0; i < kW * kH; ++i) {
        EXPECT_EQ(img[i * 4U + 3U], original[i * 4U + 3U]) << "Alpha modified at idx=" << i;
    }

    // Center opaque pixel untouched.
    const size_t cOff = (2 * kW + 2) * 4U;
    EXPECT_EQ(img[cOff + 0], 200);
    EXPECT_EQ(img[cOff + 1], 60);
    EXPECT_EQ(img[cOff + 2], 40);

    // Stale magenta neighbor overwritten with center red.
    const size_t staleOff = (1 * kW + 2) * 4U;
    EXPECT_EQ(img[staleOff + 0], 200);
    EXPECT_EQ(img[staleOff + 1], 60);
    EXPECT_EQ(img[staleOff + 2], 40);

    // Ring-2 corner (0, 0) untouched when iterations == 1.
    EXPECT_EQ(img[0], 0);
    EXPECT_EQ(img[1], 0);
    EXPECT_EQ(img[2], 0);

    // Calling with iterations == 2 on the original image reaches both rings (8 + 16 = 24).
    std::vector<uint8_t> img2 = original;
    const size_t filled2 = DilateRgbaTransparentEdges(img2.data(), kW, kH, 2);
    EXPECT_EQ(filled2, 24U);
    EXPECT_EQ(img2[0], 200);
    EXPECT_EQ(img2[1], 60);
    EXPECT_EQ(img2[2], 40);
    EXPECT_EQ(img2[3], 0);
    for (size_t i = 0; i < kW * kH; ++i) {
        EXPECT_EQ(img2[i * 4U + 3U], original[i * 4U + 3U]) << "Alpha modified at idx=" << i;
    }
}

TEST(GlesTexturePreprocessTest, WeightsCardinalAndHigherAlphaNeighbors) {
    // 3x3 image verifying cardinal (w=2*a) vs diagonal (w=1*a) neighbor weighting.
    constexpr int32_t kW = 3;
    constexpr int32_t kH = 3;
    std::vector<uint8_t> img(kW * kH * 4, 0);
    auto setPx = [&](int32_t x, int32_t y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        const size_t off = (static_cast<size_t>(y) * kW + static_cast<size_t>(x)) * 4U;
        img[off + 0] = r;
        img[off + 1] = g;
        img[off + 2] = b;
        img[off + 3] = a;
    };
    setPx(1, 0, 255, 0, 0, 200); // cardinal north, high alpha
    setPx(0, 0, 0, 0, 255, 20);  // diagonal NW, low alpha
    setPx(2, 1, 0, 255, 0, 200); // cardinal east, high alpha

    const size_t filled = DilateRgbaTransparentEdges(img.data(), kW, kH, 1);
    EXPECT_GT(filled, 0U);

    // Center (1,1): N weight = 2*200=400, E weight = 2*200=400, NW weight = 1*20=20; total = 820.
    // Expected R = round(255*400/820) = 124, G = round(255*400/820) = 124, B = round(255*20/820) = 6.
    const size_t mid = (1 * kW + 1) * 4U;
    EXPECT_EQ(img[mid + 0], 124);
    EXPECT_EQ(img[mid + 1], 124);
    EXPECT_EQ(img[mid + 2], 6);
    EXPECT_EQ(img[mid + 3], 0);
}

TEST(GlesTexturePreprocessTest, HandlesDegenerateEdgeCasesSafely) {
    EXPECT_EQ(DilateRgbaTransparentEdges(nullptr, 4, 4, 2), 0U);
    EXPECT_FALSE(HasDilatableTransparentEdge(nullptr, 4, 4));

    std::vector<uint8_t> opaque(4 * 4 * 4, 255);
    EXPECT_FALSE(HasDilatableTransparentEdge(opaque.data(), 4, 4));
    EXPECT_EQ(DilateRgbaTransparentEdges(opaque.data(), 4, 4, 2), 0U);

    std::vector<uint8_t> empty(4 * 4 * 4, 0);
    EXPECT_FALSE(HasDilatableTransparentEdge(empty.data(), 4, 4));
    EXPECT_EQ(DilateRgbaTransparentEdges(empty.data(), 4, 4, 2), 0U);

    EXPECT_EQ(DilateRgbaTransparentEdges(empty.data(), 0, 4, 2), 0U);
    EXPECT_EQ(DilateRgbaTransparentEdges(empty.data(), 4, -1, 2), 0U);
    EXPECT_EQ(DilateRgbaTransparentEdges(empty.data(), 4, 4, 0), 0U);
}

TEST(GlesStateMachineTest, TracksContentBoundsAndResetsOnReallocOrDelete) {
    GlesStateMachine state;
    state.BindTexture(gl_const::kTexture2D, 11);
    state.TexImage2D(gl_const::kTexture2D, 0, gl_const::kRgba, 2048, 1024, gl_const::kRgba);

    TextureMetadata meta = state.ActiveTextureMetadata(gl_const::kTexture2D);
    EXPECT_EQ(meta.width, 2048);
    EXPECT_EQ(meta.height, 1024);
    EXPECT_EQ(meta.contentWidth, 2048);
    EXPECT_EQ(meta.contentHeight, 1024);
    EXPECT_EQ(meta.subImageUpdateCount, 0U);

    // Initial origin upload refines active content bounds (non-POT asset in POT texture).
    state.TexSubImage2D(gl_const::kTexture2D, 0, 0, 0, 1200, 640);
    meta = state.ActiveTextureMetadata(gl_const::kTexture2D);
    EXPECT_EQ(meta.contentWidth, 1200);
    EXPECT_EQ(meta.contentHeight, 640);
    EXPECT_EQ(meta.subImageUpdateCount, 1U);

    // Subsequent sub-image updates do not shrink content bounds and increment update count.
    state.TexSubImage2D(gl_const::kTexture2D, 0, 10, 10, 64, 64);
    meta = state.ActiveTextureMetadata(gl_const::kTexture2D);
    EXPECT_EQ(meta.contentWidth, 1200);
    EXPECT_EQ(meta.contentHeight, 640);
    EXPECT_EQ(meta.subImageUpdateCount, 2U);

    // Reallocation resets bounds and update count.
    state.TexImage2D(gl_const::kTexture2D, 0, gl_const::kRgba, 512, 512, gl_const::kRgba);
    meta = state.ActiveTextureMetadata(gl_const::kTexture2D);
    EXPECT_EQ(meta.width, 512);
    EXPECT_EQ(meta.height, 512);
    EXPECT_EQ(meta.contentWidth, 512);
    EXPECT_EQ(meta.contentHeight, 512);
    EXPECT_EQ(meta.subImageUpdateCount, 0U);

    // DeleteTextures clears metadata and unbinds.
    const uint32_t delId = 11;
    state.DeleteTextures(1, &delId);
    meta = state.ActiveTextureMetadata(gl_const::kTexture2D);
    EXPECT_EQ(meta.width, 0);
    EXPECT_EQ(meta.height, 0);
    EXPECT_EQ(meta.format, 0U);
}

TEST(GlesFilterPolicyTest, ResolvesStaticAtlasAdaptiveSamplingOnlyInEs3Fsr) {
    const TextureMetadata staticRgba{512, 512, 512, 512, gl_const::kRgba, 1};
    const TextureMetadata directRgba{1024, 1024, 1024, 1024, gl_const::kRgba, 0};
    const TextureMetadata dynamicRgba{512, 512, 512, 512, gl_const::kRgba, 2};
    const TextureMetadata staticRgb{512, 512, 512, 512, gl_const::kRgb, 1};
    const TextureMetadata alphaFont{2048, 1024, 2048, 1024, gl_const::kAlpha, 1};
    const TextureMetadata tinyTint{1, 1, 1, 1, gl_const::kRgba, 0};
    const TextureMetadata tinyTintInPot{4, 4, 1, 1, gl_const::kRgba, 1};
    const TextureScale magScale{2.0f, 2.0f};
    const TextureScale mixedScale{0.5f, 1.5f};
    const TextureScale minScale{0.5f, 0.8f};
    const TextureScale oneToOne{1.0f, 1.0f};

    // Static RGBA atlases magnified under ES 3.0 FSR mode get adaptive sampling.
    EXPECT_EQ(
        ResolveTextureSamplePath(TextureFilterMode::kFsr, 3, false, staticRgba, magScale),
        TextureSamplePath::kStaticAtlasAdaptive);
    EXPECT_EQ(
        ResolveTextureSamplePath(TextureFilterMode::kFsr, 3, false, directRgba, magScale),
        TextureSamplePath::kStaticAtlasAdaptive);

    // GL_ALPHA fonts, 1x1 tint, GL_LINEAR mode, and <=1x draws stay strictly GL_LINEAR.
    EXPECT_EQ(
        ResolveTextureSamplePath(TextureFilterMode::kFsr, 3, true, alphaFont, magScale),
        TextureSamplePath::kLinear);
    EXPECT_EQ(
        ResolveTextureSamplePath(TextureFilterMode::kFsr, 3, false, alphaFont, magScale),
        TextureSamplePath::kLinear);
    EXPECT_EQ(
        ResolveTextureSamplePath(TextureFilterMode::kFsr, 3, false, tinyTint, magScale),
        TextureSamplePath::kLinear);
    EXPECT_EQ(
        ResolveTextureSamplePath(TextureFilterMode::kFsr, 3, false, tinyTintInPot, magScale),
        TextureSamplePath::kLinear);
    EXPECT_EQ(
        ResolveTextureSamplePath(TextureFilterMode::kLinear, 3, false, staticRgba, magScale),
        TextureSamplePath::kLinear);
    EXPECT_EQ(
        ResolveTextureSamplePath(TextureFilterMode::kFsr, 3, false, staticRgba, minScale),
        TextureSamplePath::kLinear);
    EXPECT_EQ(
        ResolveTextureSamplePath(TextureFilterMode::kFsr, 3, false, staticRgba, oneToOne),
        TextureSamplePath::kLinear);

    // Mixed min/mag axis degrades to per-axis Sharp-Bilinear instead of 4x4 Catmull-Rom.
    EXPECT_EQ(
        ResolveTextureSamplePath(TextureFilterMode::kFsr, 3, false, staticRgba, mixedScale),
        TextureSamplePath::kSharpBilinear);

    // Dynamic RGBA, GL_RGB, ES 2.0 fallback, MMPX, and Sharp-Bilinear stay on Sharp-Bilinear.
    EXPECT_EQ(
        ResolveTextureSamplePath(TextureFilterMode::kFsr, 3, false, dynamicRgba, magScale),
        TextureSamplePath::kSharpBilinear);
    EXPECT_EQ(
        ResolveTextureSamplePath(TextureFilterMode::kFsr, 3, false, staticRgb, magScale),
        TextureSamplePath::kSharpBilinear);
    EXPECT_EQ(
        ResolveTextureSamplePath(TextureFilterMode::kFsr, 2, false, staticRgba, magScale),
        TextureSamplePath::kSharpBilinear);
    EXPECT_EQ(
        ResolveTextureSamplePath(TextureFilterMode::kMmpx, 3, false, staticRgba, magScale),
        TextureSamplePath::kSharpBilinear);
    EXPECT_EQ(
        ResolveTextureSamplePath(TextureFilterMode::kSharpBilinear, 3, false, staticRgba, magScale),
        TextureSamplePath::kSharpBilinear);
}

TEST(GlesFilterPolicyTest, ClampsStaticAtlasSharpnessAndGuardsNonFiniteValues) {
    EXPECT_FLOAT_EQ(ClampStaticAtlasSharpness(0.0f), 0.0f);
    EXPECT_FLOAT_EQ(ClampStaticAtlasSharpness(0.25f), 0.25f);
    EXPECT_FLOAT_EQ(ClampStaticAtlasSharpness(0.75f), 0.75f);
    EXPECT_FLOAT_EQ(ClampStaticAtlasSharpness(1.0f), 1.0f);
    EXPECT_FLOAT_EQ(ClampStaticAtlasSharpness(-0.5f), 0.0f);
    EXPECT_FLOAT_EQ(ClampStaticAtlasSharpness(2.5f), 1.0f);
    EXPECT_FLOAT_EQ(
        ClampStaticAtlasSharpness(std::numeric_limits<float>::quiet_NaN()),
        kDefaultStaticAtlasSharpness);
    EXPECT_FLOAT_EQ(
        ClampStaticAtlasSharpness(std::numeric_limits<float>::infinity()),
        kDefaultStaticAtlasSharpness);
    EXPECT_FLOAT_EQ(
        ClampStaticAtlasSharpness(-std::numeric_limits<float>::infinity()),
        kDefaultStaticAtlasSharpness);
}

} // namespace
