#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>

#include "bridge/bionic_compat/bionic_compat_core.h"

namespace {

using inotia4::bridge::bionic_compat::CheckFdBounds;
using inotia4::bridge::bionic_compat::CheckedStrncpy;
using inotia4::bridge::bionic_compat::ClassifyFakeFile;
using inotia4::bridge::bionic_compat::FakeStdioSlot;
using inotia4::bridge::bionic_compat::LookupSystemProperty;
using inotia4::bridge::bionic_compat::MapAndroidLogPriorityToHilogLevel;
using inotia4::bridge::bionic_compat::ReadStatSummaryFromBytes;
using inotia4::bridge::bionic_compat::StrncpyChkStatus;
using inotia4::bridge::bionic_compat::kBionicFileSize;
using inotia4::bridge::bionic_compat::kFakeStdioTableSize;
using inotia4::bridge::bionic_compat::kPropValueMax;
using inotia4::bridge::bionic_compat::kStatCtimOffset;
using inotia4::bridge::bionic_compat::kStatModeOffset;
using inotia4::bridge::bionic_compat::kStatSizeOffset;

TEST(BionicCompatTest, ClassifiesFakeStdioSlotsBy152ByteStride) {
    alignas(16) std::array<uint8_t, kFakeStdioTableSize> fakeTable{};
    const uint8_t external = 0;

    EXPECT_EQ(ClassifyFakeFile(fakeTable.data() + 0 * kBionicFileSize, fakeTable.data()), FakeStdioSlot::kStdin);
    EXPECT_EQ(ClassifyFakeFile(fakeTable.data() + 1 * kBionicFileSize, fakeTable.data()), FakeStdioSlot::kStdout);
    EXPECT_EQ(ClassifyFakeFile(fakeTable.data() + 2 * kBionicFileSize, fakeTable.data()), FakeStdioSlot::kStderr);

    // Misaligned interior pointer and unrelated pointer must NOT match.
    EXPECT_EQ(ClassifyFakeFile(fakeTable.data() + 16, fakeTable.data()), FakeStdioSlot::kNotFake);
    EXPECT_EQ(ClassifyFakeFile(&external, fakeTable.data()), FakeStdioSlot::kNotFake);
    EXPECT_EQ(ClassifyFakeFile(nullptr, fakeTable.data()), FakeStdioSlot::kNotFake);
}

TEST(BionicCompatTest, ValidatesFdSetBounds) {
    EXPECT_TRUE(CheckFdBounds(0, 128));
    EXPECT_TRUE(CheckFdBounds(1023, 128));
    EXPECT_FALSE(CheckFdBounds(-1, 128));
    EXPECT_FALSE(CheckFdBounds(1024, 128));
    EXPECT_FALSE(CheckFdBounds(5, 64));
}

TEST(BionicCompatTest, ReturnsSafeOfflineSystemProperties) {
    char buf[kPropValueMax]{};
    EXPECT_EQ(LookupSystemProperty("ro.arch", buf, sizeof(buf)), 0);
    EXPECT_STREQ(buf, "");

    EXPECT_GT(LookupSystemProperty("ro.product.model", buf, sizeof(buf)), 0);
    EXPECT_STREQ(buf, "HarmonyOS");

    EXPECT_EQ(LookupSystemProperty("ro.build.version.sdk", buf, sizeof(buf)), 2);
    EXPECT_STREQ(buf, "23");

    EXPECT_EQ(LookupSystemProperty("ro.unknown.prop", buf, sizeof(buf)), 0);
    EXPECT_STREQ(buf, "");
}

TEST(BionicCompatTest, CheckedStrncpyCopiesAndDetectsOverflow) {
    char dst[8]{};
    std::memset(dst, 'X', sizeof(dst));

    EXPECT_EQ(CheckedStrncpy(dst, "hi", 6, sizeof(dst), 3), StrncpyChkStatus::kOk);
    EXPECT_STREQ(dst, "hi");
    EXPECT_EQ(dst[5], '\0');
    EXPECT_EQ(dst[6], 'X');

    // Copying exactly srcLen bytes without reading past srcLen is valid.
    EXPECT_EQ(CheckedStrncpy(dst, "abcd", 2, sizeof(dst), 2), StrncpyChkStatus::kOk);
    EXPECT_EQ(dst[0], 'a');
    EXPECT_EQ(dst[1], 'b');

    EXPECT_EQ(CheckedStrncpy(dst, "hi", 9, sizeof(dst), 3), StrncpyChkStatus::kDstOverflow);
    EXPECT_EQ(CheckedStrncpy(dst, "abcdef", 5, sizeof(dst), 3), StrncpyChkStatus::kSrcOverflow);
}

TEST(BionicCompatTest, MapsAndroidLogPrioritiesToHilogLevels) {
    EXPECT_EQ(MapAndroidLogPriorityToHilogLevel(2), 3); // VERBOSE -> DEBUG
    EXPECT_EQ(MapAndroidLogPriorityToHilogLevel(3), 3); // DEBUG -> DEBUG
    EXPECT_EQ(MapAndroidLogPriorityToHilogLevel(4), 4); // INFO -> INFO
    EXPECT_EQ(MapAndroidLogPriorityToHilogLevel(5), 5); // WARN -> WARN
    EXPECT_EQ(MapAndroidLogPriorityToHilogLevel(6), 6); // ERROR -> ERROR
    EXPECT_EQ(MapAndroidLogPriorityToHilogLevel(7), 7); // FATAL -> FATAL
}

TEST(BionicCompatTest, ReadsStatFieldsAtVerifiedAarch64Offsets) {
    std::array<uint8_t, 128> raw{};
    const uint32_t mode = 0x41ed; // S_IFDIR | 0755
    const int64_t fileSize = 2950872;
    const int64_t ctimeSec = 1700000000;
    std::memcpy(raw.data() + kStatModeOffset, &mode, sizeof(mode));
    std::memcpy(raw.data() + kStatSizeOffset, &fileSize, sizeof(fileSize));
    std::memcpy(raw.data() + kStatCtimOffset, &ctimeSec, sizeof(ctimeSec));

    const auto summary = ReadStatSummaryFromBytes(raw.data(), raw.size());
    EXPECT_EQ(summary.mode, mode);
    EXPECT_EQ(summary.size, fileSize);
    EXPECT_EQ(summary.ctimeSec, ctimeSec);
}

} // namespace
