#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "core/dat_header.h"
#include "core/fixed_point.h"

namespace {

using inotia4::core::DatHeaderInfo;
using inotia4::core::DatKind;
using inotia4::core::FixedToFloat;
using inotia4::core::FloatToFixed;
using inotia4::core::Mat4;
using inotia4::core::MatrixStack;
using inotia4::core::ParseDatHeader;

TEST(FixedPointTest, RoundTripCommonValues) {
    EXPECT_FLOAT_EQ(FixedToFloat(65536), 1.0f);
    EXPECT_FLOAT_EQ(FixedToFloat(-32768), -0.5f);
    EXPECT_EQ(FloatToFixed(1.0f), 65536);
    EXPECT_EQ(FloatToFixed(-2.25f), -147456);
    EXPECT_NEAR(FixedToFloat(FloatToFixed(3.14159f)), 3.14159f, 1e-4f);
}

TEST(MatrixStackTest, PushMultiplyAndPopRestoresTop) {
    MatrixStack stack(4);
    EXPECT_EQ(stack.Depth(), 1u);

    stack.Multiply(Mat4::Translation(10.0f, 20.0f, 0.0f));
    EXPECT_FLOAT_EQ(stack.Top().At(0, 3), 10.0f);
    EXPECT_FLOAT_EQ(stack.Top().At(1, 3), 20.0f);

    ASSERT_TRUE(stack.Push());
    EXPECT_EQ(stack.Depth(), 2u);
    stack.Multiply(Mat4::Scale(2.0f, 3.0f, 1.0f));
    EXPECT_FLOAT_EQ(stack.Top().At(0, 0), 2.0f);
    EXPECT_FLOAT_EQ(stack.Top().At(1, 1), 3.0f);

    ASSERT_TRUE(stack.Pop());
    EXPECT_EQ(stack.Depth(), 1u);
    EXPECT_FLOAT_EQ(stack.Top().At(0, 0), 1.0f);
    EXPECT_FLOAT_EQ(stack.Top().At(0, 3), 10.0f);
    EXPECT_FALSE(stack.Pop());
}

TEST(MatrixStackTest, EnforcesMaxDepth) {
    MatrixStack stack(2);
    EXPECT_TRUE(stack.Push());
    EXPECT_FALSE(stack.Push());
    EXPECT_EQ(stack.Depth(), 2u);
}

TEST(MatrixStackTest, ConvertsFromFixedArray) {
    int32_t fixed[16]{};
    fixed[0] = FloatToFixed(1.0f);
    fixed[5] = FloatToFixed(1.0f);
    fixed[10] = FloatToFixed(1.0f);
    fixed[15] = FloatToFixed(1.0f);
    fixed[12] = FloatToFixed(5.5f);

    const Mat4 mat = Mat4::FromFixed(fixed);
    EXPECT_FLOAT_EQ(mat.At(0, 0), 1.0f);
    EXPECT_FLOAT_EQ(mat.At(0, 3), 5.5f);

    int32_t roundTrip[16]{};
    mat.ToFixed(roundTrip);
    EXPECT_EQ(roundTrip[0], 65536);
    EXPECT_EQ(roundTrip[12], FloatToFixed(5.5f));
}

TEST(MatrixStackTest, OrthoMapsScreenBoundsToClipSpace) {
    // 800x480 2D screen with y-down: left=0, right=800, bottom=480, top=0, near=-1, far=1
    const Mat4 ortho = Mat4::Ortho(0.0f, 800.0f, 480.0f, 0.0f, -1.0f, 1.0f);
    // Point (800, 0, 0) -> clip (+1, +1, 0)
    const float xRight = ortho.At(0, 0) * 800.0f + ortho.At(0, 1) * 0.0f + ortho.At(0, 3);
    const float yTop = ortho.At(1, 0) * 800.0f + ortho.At(1, 1) * 0.0f + ortho.At(1, 3);
    EXPECT_NEAR(xRight, 1.0f, 1e-5f);
    EXPECT_NEAR(yTop, 1.0f, 1e-5f);

    // Point (0, 480, 0) -> clip (-1, -1, 0)
    const float xLeft = ortho.At(0, 0) * 0.0f + ortho.At(0, 1) * 480.0f + ortho.At(0, 3);
    const float yBottom = ortho.At(1, 0) * 0.0f + ortho.At(1, 1) * 480.0f + ortho.At(1, 3);
    EXPECT_NEAR(xLeft, -1.0f, 1e-5f);
    EXPECT_NEAR(yBottom, -1.0f, 1e-5f);
}

TEST(MatrixStackTest, FrustumMatchesOpenGlPerspectiveEntries) {
    const Mat4 frustum = Mat4::Frustum(-1.0f, 1.0f, -1.0f, 1.0f, 1.0f, 10.0f);
    EXPECT_NEAR(frustum.At(0, 0), 1.0f, 1e-5f);
    EXPECT_NEAR(frustum.At(1, 1), 1.0f, 1e-5f);
    EXPECT_NEAR(frustum.At(2, 2), -11.0f / 9.0f, 1e-5f);
    EXPECT_NEAR(frustum.At(2, 3), -20.0f / 9.0f, 1e-5f);
    EXPECT_NEAR(frustum.At(3, 2), -1.0f, 1e-5f);
    EXPECT_NEAR(frustum.At(3, 3), 0.0f, 1e-5f);
}

TEST(MatrixStackTest, RotationRotatesBasisVectorsRightHanded) {
    const Mat4 rotZ90 = Mat4::Rotation(90.0f, 0.0f, 0.0f, 1.0f);
    // (1, 0, 0) -> (0, 1, 0)
    EXPECT_NEAR(rotZ90.At(0, 0), 0.0f, 1e-5f);
    EXPECT_NEAR(rotZ90.At(1, 0), 1.0f, 1e-5f);
    // (0, 1, 0) -> (-1, 0, 0)
    EXPECT_NEAR(rotZ90.At(0, 1), -1.0f, 1e-5f);
    EXPECT_NEAR(rotZ90.At(1, 1), 0.0f, 1e-5f);
    // Zero axis returns identity safely.
    const Mat4 zeroAxis = Mat4::Rotation(45.0f, 0.0f, 0.0f, 0.0f);
    EXPECT_FLOAT_EQ(zeroAxis.At(0, 0), 1.0f);
    EXPECT_FLOAT_EQ(zeroAxis.At(1, 1), 1.0f);
}

TEST(MatrixStackTest, LoadsFromFloatArray) {
    float raw[16]{};
    raw[0] = 2.0f;
    raw[5] = 3.0f;
    raw[10] = 4.0f;
    raw[15] = 1.0f;
    raw[13] = -7.0f;
    const Mat4 mat = Mat4::FromFloat(raw);
    EXPECT_FLOAT_EQ(mat.At(0, 0), 2.0f);
    EXPECT_FLOAT_EQ(mat.At(1, 3), -7.0f);
}

TEST(DatHeaderTest, ParsesLzmaCompressedHeader) {
    // 01 00 + 5D 00 00 00 01 + 285986 (0x00045D22) + high word 0
    const std::array<uint8_t, 18> sample = {
        0x01, 0x00,
        0x5D, 0x00, 0x00, 0x00, 0x01,
        0x22, 0x5D, 0x04, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0xAA, 0xBB, 0xCC,
    };

    const DatHeaderInfo info = ParseDatHeader(sample.data(), sample.size());
    EXPECT_EQ(info.kind, DatKind::kLzmaCompressed);
    EXPECT_EQ(info.lzmaProps, 0x5D);
    EXPECT_EQ(info.dictSize, 0x01000000u);
    EXPECT_EQ(info.uncompressedSize, 285986u);
    EXPECT_EQ(info.highSizeWord, 0u);
    EXPECT_EQ(info.payloadOffset, 15u);
}

TEST(DatHeaderTest, TreatsRawPayloadAsUncompressed) {
    const std::array<uint8_t, 4> sample = {0x10, 0x20, 0x30, 0x40};
    const DatHeaderInfo info = ParseDatHeader(sample.data(), sample.size());
    EXPECT_EQ(info.kind, DatKind::kUncompressed);
    EXPECT_EQ(info.uncompressedSize, 4u);
    EXPECT_EQ(info.payloadOffset, 0u);
}

TEST(DatHeaderTest, RejectsNullOrEmptyInput) {
    EXPECT_EQ(ParseDatHeader(nullptr, 10).kind, DatKind::kInvalid);
    const uint8_t byte = 0x01;
    EXPECT_EQ(ParseDatHeader(&byte, 0).kind, DatKind::kInvalid);
}

} // namespace
