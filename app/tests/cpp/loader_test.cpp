#include <gtest/gtest.h>

#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "bridge/loader/elf64_image.h"
#include "bridge/loader/symbol_router.h"

namespace {

using inotia4::bridge::loader::ComputeRelocationValue;
using inotia4::bridge::loader::Elf64Image;
using inotia4::bridge::loader::FindExportOffset;
using inotia4::bridge::loader::ParseElf64Image;
using inotia4::bridge::loader::SymbolResolution;
using inotia4::bridge::loader::SymbolRouter;
using inotia4::bridge::loader::SymbolSource;
using inotia4::bridge::loader::kDtFiniArray;
using inotia4::bridge::loader::kDtFiniArraySz;
using inotia4::bridge::loader::kDtFlags;
using inotia4::bridge::loader::kDtGnuHash;
using inotia4::bridge::loader::kDtInitArray;
using inotia4::bridge::loader::kDtInitArraySz;
using inotia4::bridge::loader::kDtJmpRel;
using inotia4::bridge::loader::kDtNeeded;
using inotia4::bridge::loader::kDtNull;
using inotia4::bridge::loader::kDtPltRel;
using inotia4::bridge::loader::kDtPltRelSz;
using inotia4::bridge::loader::kDtRela;
using inotia4::bridge::loader::kDtRelaEnt;
using inotia4::bridge::loader::kDtRelaSz;
using inotia4::bridge::loader::kDtStrSz;
using inotia4::bridge::loader::kDtStrTab;
using inotia4::bridge::loader::kDtSymEnt;
using inotia4::bridge::loader::kDtSymTab;
using inotia4::bridge::loader::kDfBindNow;
using inotia4::bridge::loader::kElfClass64;
using inotia4::bridge::loader::kElfData2Lsb;
using inotia4::bridge::loader::kEmAarch64;
using inotia4::bridge::loader::kEtDyn;
using inotia4::bridge::loader::kPfR;
using inotia4::bridge::loader::kPfW;
using inotia4::bridge::loader::kPfX;
using inotia4::bridge::loader::kPtDynamic;
using inotia4::bridge::loader::kPtGnuRelro;
using inotia4::bridge::loader::kPtLoad;
using inotia4::bridge::loader::kRAarch64Abs64;
using inotia4::bridge::loader::kRAarch64GlobDat;
using inotia4::bridge::loader::kRAarch64JumpSlot;
using inotia4::bridge::loader::kRAarch64Relative;

void WriteU16(std::vector<uint8_t>& buf, size_t off, uint16_t v) {
    std::memcpy(buf.data() + off, &v, sizeof(v));
}
void WriteU32(std::vector<uint8_t>& buf, size_t off, uint32_t v) {
    std::memcpy(buf.data() + off, &v, sizeof(v));
}
void WriteU64(std::vector<uint8_t>& buf, size_t off, uint64_t v) {
    std::memcpy(buf.data() + off, &v, sizeof(v));
}
void WriteI64(std::vector<uint8_t>& buf, size_t off, int64_t v) {
    std::memcpy(buf.data() + off, &v, sizeof(v));
}

void WritePhdr(
    std::vector<uint8_t>& buf,
    size_t off,
    uint32_t pType,
    uint32_t pFlags,
    uint64_t pOffset,
    uint64_t pVaddr,
    uint64_t pFilesz,
    uint64_t pMemsz,
    uint64_t pAlign) {
    WriteU32(buf, off + 0, pType);
    WriteU32(buf, off + 4, pFlags);
    WriteU64(buf, off + 8, pOffset);
    WriteU64(buf, off + 16, pVaddr);
    WriteU64(buf, off + 24, pVaddr); // p_paddr
    WriteU64(buf, off + 32, pFilesz);
    WriteU64(buf, off + 40, pMemsz);
    WriteU64(buf, off + 48, pAlign);
}

void WriteDyn(std::vector<uint8_t>& buf, size_t off, int64_t tag, uint64_t val) {
    WriteI64(buf, off + 0, tag);
    WriteU64(buf, off + 8, val);
}

void WriteSym(
    std::vector<uint8_t>& buf,
    size_t off,
    uint32_t nameOff,
    uint8_t info,
    uint16_t shndx,
    uint64_t value,
    uint64_t size) {
    WriteU32(buf, off + 0, nameOff);
    buf[off + 4] = info;
    buf[off + 5] = 0; // st_other
    WriteU16(buf, off + 6, shndx);
    WriteU64(buf, off + 8, value);
    WriteU64(buf, off + 16, size);
}

void WriteRela(std::vector<uint8_t>& buf, size_t off, uint64_t rOff, uint32_t sym, uint32_t type, int64_t addend) {
    WriteU64(buf, off + 0, rOff);
    const uint64_t info = (static_cast<uint64_t>(sym) << 32) | type;
    WriteU64(buf, off + 8, info);
    WriteI64(buf, off + 16, addend);
}

uint32_t GnuHash(const char* s) {
    uint32_t h = 5381u;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p != 0; ++p) {
        h = (h << 5) + h + *p;
    }
    return h;
}

// Builds a minimal valid ELF64 AArch64 shared object with:
// - 2 PT_LOAD segments (RX code + RW data with .bss)
// - 1 PT_GNU_RELRO segment
// - PT_DYNAMIC containing DT_NEEDED, DT_GNU_HASH, DT_SYMTAB, DT_STRTAB,
//   DT_RELA, DT_JMPREL, DT_INIT_ARRAY, DT_FINI_ARRAY, DT_FLAGS(BIND_NOW)
// - 3 symbols: [0]=UNDEF, [1]="__android_log_print" (UNDEF), [2]="JNI_OnLoad" (defined @ 0x1000)
std::vector<uint8_t> BuildSyntheticElf64() {
    std::vector<uint8_t> buf(0x6000, 0);

    // ELF header (64 bytes).
    buf[0] = 0x7f;
    buf[1] = 'E';
    buf[2] = 'L';
    buf[3] = 'F';
    buf[4] = kElfClass64;
    buf[5] = kElfData2Lsb;
    buf[6] = 1; // EV_CURRENT
    WriteU16(buf, 16, kEtDyn);
    WriteU16(buf, 18, kEmAarch64);
    WriteU32(buf, 20, 1); // EV_CURRENT
    WriteU64(buf, 32, 64); // e_phoff
    WriteU16(buf, 52, 64); // e_ehsize
    WriteU16(buf, 54, 56); // e_phentsize
    WriteU16(buf, 56, 4);  // e_phnum

    // Layout inside file / vaddr (identity mapped for simplicity).
    const uint64_t kStrTabOff = 0x0400;
    const uint64_t kSymTabOff = 0x0500;
    const uint64_t kGnuHashOff = 0x0600;
    const uint64_t kRelaDynOff = 0x0700;
    const uint64_t kRelaPltOff = 0x0800;
    const uint64_t kDynamicOff = 0x4000;
    const uint64_t kInitArrayOff = 0x4200;
    const uint64_t kFiniArrayOff = 0x4210;

    // 4 program headers.
    WritePhdr(buf, 64 + 0 * 56, kPtLoad, kPfR | kPfX, 0x0000, 0x0000, 0x2000, 0x2000, 0x4000);
    WritePhdr(buf, 64 + 1 * 56, kPtLoad, kPfR | kPfW, 0x4000, 0x4000, 0x0400, 0x1000, 0x4000);
    WritePhdr(buf, 64 + 2 * 56, kPtDynamic, kPfR | kPfW, kDynamicOff, kDynamicOff, 0x200, 0x200, 8);
    WritePhdr(buf, 64 + 3 * 56, kPtGnuRelro, kPfR, 0x4000, 0x4000, 0x0300, 0x0300, 1);

    // .dynstr: "\0libc.so\0__android_log_print\0JNI_OnLoad\0"
    const char dynstr[] = "\0libc.so\0__android_log_print\0JNI_OnLoad";
    std::memcpy(buf.data() + kStrTabOff, dynstr, sizeof(dynstr));
    const uint32_t kOffLibc = 1;
    const uint32_t kOffLogPrint = 9;
    const uint32_t kOffJniOnLoad = 29;

    // .dynsym (3 entries, 24 bytes each).
    WriteSym(buf, kSymTabOff + 0 * 24, 0, 0, 0, 0, 0);
    WriteSym(buf, kSymTabOff + 1 * 24, kOffLogPrint, 0x12, 0, 0, 0);
    WriteSym(buf, kSymTabOff + 2 * 24, kOffJniOnLoad, 0x12, 1, 0x1000, 16);

    // .gnu.hash with nbuckets=1, symoffset=2, bloom_size=1, bloom_shift=6.
    WriteU32(buf, kGnuHashOff + 0, 1); // nbuckets
    WriteU32(buf, kGnuHashOff + 4, 2); // symoffset (first defined symbol is index 2)
    WriteU32(buf, kGnuHashOff + 8, 1); // bloom_size
    WriteU32(buf, kGnuHashOff + 12, 6); // bloom_shift
    WriteU64(buf, kGnuHashOff + 16, ~uint64_t{0}); // bloom word
    WriteU32(buf, kGnuHashOff + 24, 2); // bucket[0] -> sym 2
    WriteU32(buf, kGnuHashOff + 28, GnuHash("JNI_OnLoad") | 1u); // chain[0] (end-of-chain bit)

    // .rela.dyn (2 entries).
    WriteRela(buf, kRelaDynOff + 0 * 24, 0x4200, 0, kRAarch64Relative, 0x1200);
    WriteRela(buf, kRelaDynOff + 1 * 24, 0x4220, 2, kRAarch64GlobDat, 0);

    // .rela.plt (1 entry).
    WriteRela(buf, kRelaPltOff + 0 * 24, 0x4230, 1, kRAarch64JumpSlot, 0);

    // .dynamic entries.
    size_t d = kDynamicOff;
    WriteDyn(buf, d, kDtNeeded, kOffLibc); d += 16;
    WriteDyn(buf, d, kDtStrTab, kStrTabOff); d += 16;
    WriteDyn(buf, d, kDtStrSz, sizeof(dynstr)); d += 16;
    WriteDyn(buf, d, kDtSymTab, kSymTabOff); d += 16;
    WriteDyn(buf, d, kDtSymEnt, 24); d += 16;
    WriteDyn(buf, d, kDtGnuHash, kGnuHashOff); d += 16;
    WriteDyn(buf, d, kDtRela, kRelaDynOff); d += 16;
    WriteDyn(buf, d, kDtRelaSz, 2 * 24); d += 16;
    WriteDyn(buf, d, kDtRelaEnt, 24); d += 16;
    WriteDyn(buf, d, kDtJmpRel, kRelaPltOff); d += 16;
    WriteDyn(buf, d, kDtPltRelSz, 1 * 24); d += 16;
    WriteDyn(buf, d, kDtPltRel, kDtRela); d += 16;
    WriteDyn(buf, d, kDtInitArray, kInitArrayOff); d += 16;
    WriteDyn(buf, d, kDtInitArraySz, 8); d += 16;
    WriteDyn(buf, d, kDtFiniArray, kFiniArrayOff); d += 16;
    WriteDyn(buf, d, kDtFiniArraySz, 8); d += 16;
    WriteDyn(buf, d, kDtFlags, kDfBindNow); d += 16;
    WriteDyn(buf, d, kDtNull, 0);

    return buf;
}

TEST(Elf64ImageTest, ParsesSyntheticAarch64SharedObject) {
    const auto bytes = BuildSyntheticElf64();
    Elf64Image image;
    std::string error;

    ASSERT_TRUE(ParseElf64Image(bytes.data(), bytes.size(), &image, &error)) << error;
    EXPECT_EQ(image.loadSegments.size(), 2u);
    EXPECT_EQ(image.minVaddr, 0u);
    EXPECT_EQ(image.totalSpan, 0x8000u); // 0x5000 rounded up to 0x4000 alignment
    EXPECT_TRUE(image.relro.present);
    EXPECT_EQ(image.relro.vaddr, 0x4000u);
    EXPECT_EQ(image.relro.memsz, 0x0300u);
    EXPECT_TRUE(image.bindNow);

    ASSERT_EQ(image.needed.size(), 1u);
    EXPECT_EQ(image.needed[0], "libc.so");

    ASSERT_EQ(image.symbols.size(), 3u);
    EXPECT_EQ(image.symbols[1].name, "__android_log_print");
    EXPECT_FALSE(image.symbols[1].IsDefined());
    EXPECT_EQ(image.symbols[2].name, "JNI_OnLoad");
    EXPECT_TRUE(image.symbols[2].IsDefined());
    EXPECT_EQ(image.symbols[2].value, 0x1000u);

    ASSERT_EQ(image.relocations.size(), 3u);
    EXPECT_EQ(image.relocations[0].type, kRAarch64Relative);
    EXPECT_EQ(image.relocations[0].addend, 0x1200);
    EXPECT_FALSE(image.relocations[0].isPlt);
    EXPECT_EQ(image.relocations[1].type, kRAarch64GlobDat);
    EXPECT_EQ(image.relocations[1].symIndex, 2u);
    EXPECT_EQ(image.relocations[2].type, kRAarch64JumpSlot);
    EXPECT_EQ(image.relocations[2].symIndex, 1u);
    EXPECT_TRUE(image.relocations[2].isPlt);

    EXPECT_EQ(image.initArrayVaddr, 0x4200u);
    EXPECT_EQ(image.initArraySize, 8u);
    EXPECT_EQ(image.finiArrayVaddr, 0x4210u);
    EXPECT_EQ(image.finiArraySize, 8u);

    uint64_t jniOffset = 0;
    EXPECT_TRUE(FindExportOffset(image, "JNI_OnLoad", &jniOffset));
    EXPECT_EQ(jniOffset, 0x1000u);
    EXPECT_FALSE(FindExportOffset(image, "__android_log_print", &jniOffset));
}

TEST(Elf64ImageTest, RejectsInvalidMagicOrNonAarch64) {
    auto bytes = BuildSyntheticElf64();
    Elf64Image image;
    std::string error;

    bytes[0] = 0x00;
    EXPECT_FALSE(ParseElf64Image(bytes.data(), bytes.size(), &image, &error));

    bytes = BuildSyntheticElf64();
    WriteU16(bytes, 18, 62); // EM_X86_64
    EXPECT_FALSE(ParseElf64Image(bytes.data(), bytes.size(), &image, &error));
}

TEST(Elf64ImageTest, ComputesAllFourAarch64RelocationTypes) {
    uint64_t value = 0;
    std::string error;

    ASSERT_TRUE(ComputeRelocationValue(kRAarch64Relative, 0x7000000000ull, 0, 0x1234, &value, &error));
    EXPECT_EQ(value, 0x7000001234ull);

    ASSERT_TRUE(ComputeRelocationValue(kRAarch64GlobDat, 0x7000000000ull, 0x5500001000ull, 8, &value, &error));
    EXPECT_EQ(value, 0x5500001008ull);

    ASSERT_TRUE(ComputeRelocationValue(kRAarch64Abs64, 0x7000000000ull, 0x5500002000ull, -16, &value, &error));
    EXPECT_EQ(value, 0x5500001ff0ull);

    ASSERT_TRUE(ComputeRelocationValue(kRAarch64JumpSlot, 0x7000000000ull, 0x5500003000ull, 0, &value, &error));
    EXPECT_EQ(value, 0x5500003000ull);

    EXPECT_FALSE(ComputeRelocationValue(999, 0x1000, 0x2000, 0, &value, &error));
}

TEST(SymbolRouterTest, ResolvesInStrictPriorityOrder) {
    SymbolRouter router;
    router.RegisterGlesShim("glClear", 0x1001);
    router.RegisterBionicCompat("glClear", 0x2001);
    router.RegisterBionicCompat("fprintf", 0x2002);
    router.SetSelfExportLookup([](std::string_view name) -> uintptr_t {
        if (name == "fprintf") return 0x3002;
        if (name == "JNI_OnLoad") return 0x3003;
        return 0;
    });
    router.SetSystemFallback([](std::string_view name) -> uintptr_t {
        if (name == "JNI_OnLoad") return 0x4003;
        if (name == "strlen") return 0x4004;
        return 0;
    });

    SymbolResolution r = router.Resolve("glClear");
    EXPECT_EQ(r.source, SymbolSource::kGlesShim);
    EXPECT_EQ(r.address, 0x1001u);

    r = router.Resolve("fprintf");
    EXPECT_EQ(r.source, SymbolSource::kBionicCompat);
    EXPECT_EQ(r.address, 0x2002u);

    r = router.Resolve("JNI_OnLoad");
    EXPECT_EQ(r.source, SymbolSource::kSelfExport);
    EXPECT_EQ(r.address, 0x3003u);

    r = router.Resolve("strlen");
    EXPECT_EQ(r.source, SymbolSource::kSystemFallback);
    EXPECT_EQ(r.address, 0x4004u);

    r = router.Resolve("missing_sym");
    EXPECT_EQ(r.source, SymbolSource::kUnresolved);
    EXPECT_EQ(r.address, 0u);
}

TEST(SymbolRouterTest, TracksAndDeduplicatesUnresolvedSymbols) {
    SymbolRouter router;
    router.RecordUnresolved("foo", kRAarch64JumpSlot);
    router.RecordUnresolved("bar", kRAarch64GlobDat);
    router.RecordUnresolved("foo", kRAarch64JumpSlot);

    ASSERT_EQ(router.UnresolvedSymbols().size(), 2u);
    EXPECT_EQ(router.UnresolvedSymbols()[0].name, "foo");
    EXPECT_EQ(router.UnresolvedSymbols()[0].count, 2u);
    EXPECT_EQ(router.UnresolvedSymbols()[1].name, "bar");
    EXPECT_EQ(router.UnresolvedSymbols()[1].count, 1u);

    router.ClearUnresolved();
    EXPECT_TRUE(router.UnresolvedSymbols().empty());
}

// Opt-in smoke test against a local unpacked ARM64 libgame.so via INOTIA4_LIBGAME_SO.
// Keeps commercial binaries strictly outside the repository.
TEST(Elf64ImageTest, ParsesRealLibgameSoWhenProvided) {
    const char* path = std::getenv("INOTIA4_LIBGAME_SO");
    if (path == nullptr || path[0] == '\0') {
        GTEST_SKIP() << "INOTIA4_LIBGAME_SO not set";
    }
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    ASSERT_TRUE(ifs.is_open()) << "Failed to open " << path;
    const std::streamsize fileSize = ifs.tellg();
    ASSERT_GT(fileSize, 0);
    ifs.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<size_t>(fileSize));
    ASSERT_TRUE(ifs.read(reinterpret_cast<char*>(bytes.data()), fileSize));

    Elf64Image image;
    std::string error;
    ASSERT_TRUE(ParseElf64Image(bytes.data(), bytes.size(), &image, &error)) << error;

    EXPECT_EQ(image.loadSegments.size(), 3u);
    EXPECT_TRUE(image.relro.present);
    EXPECT_TRUE(image.bindNow);
    EXPECT_EQ(image.needed.size(), 5u);
    EXPECT_EQ(image.initArraySize, 7u * sizeof(uint64_t));
    EXPECT_EQ(image.finiArraySize, 2u * sizeof(uint64_t));

    size_t relRelative = 0, relGlobDat = 0, relAbs64 = 0, relJumpSlot = 0;
    for (const auto& r : image.relocations) {
        switch (r.type) {
            case kRAarch64Relative: ++relRelative; break;
            case kRAarch64GlobDat: ++relGlobDat; break;
            case kRAarch64Abs64: ++relAbs64; break;
            case kRAarch64JumpSlot: ++relJumpSlot; break;
            default: FAIL() << "Unexpected relocation type: " << r.type;
        }
    }
    EXPECT_EQ(relRelative, 1301u);
    EXPECT_EQ(relGlobDat, 1946u);
    EXPECT_EQ(relAbs64, 877u);
    EXPECT_EQ(relJumpSlot, 3415u);

    uint64_t jniOffset = 0;
    ASSERT_TRUE(FindExportOffset(image, "JNI_OnLoad", &jniOffset));
    EXPECT_GT(jniOffset, 0u);
    EXPECT_LT(jniOffset, image.totalSpan);
}

} // namespace
