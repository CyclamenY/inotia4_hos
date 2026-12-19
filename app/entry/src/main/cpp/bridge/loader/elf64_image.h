#ifndef INOTIA4_BRIDGE_LOADER_ELF64_IMAGE_H_
#define INOTIA4_BRIDGE_LOADER_ELF64_IMAGE_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace inotia4::bridge::loader {

// Minimal ELF64 / AArch64 constants so host tests on Windows do not need <elf.h>.
constexpr uint8_t kElfClass64 = 2;
constexpr uint8_t kElfData2Lsb = 1;
constexpr uint16_t kEtDyn = 3;
constexpr uint16_t kEmAarch64 = 183;

constexpr uint32_t kPtLoad = 1;
constexpr uint32_t kPtDynamic = 2;
constexpr uint32_t kPtGnuRelro = 0x6474e552u;

constexpr uint32_t kPfX = 0x1u;
constexpr uint32_t kPfW = 0x2u;
constexpr uint32_t kPfR = 0x4u;

constexpr int64_t kDtNull = 0;
constexpr int64_t kDtNeeded = 1;
constexpr int64_t kDtPltRelSz = 2;
constexpr int64_t kDtHash = 4;
constexpr int64_t kDtStrTab = 5;
constexpr int64_t kDtSymTab = 6;
constexpr int64_t kDtRela = 7;
constexpr int64_t kDtRelaSz = 8;
constexpr int64_t kDtRelaEnt = 9;
constexpr int64_t kDtStrSz = 10;
constexpr int64_t kDtSymEnt = 11;
constexpr int64_t kDtPltRel = 20;
constexpr int64_t kDtJmpRel = 23;
constexpr int64_t kDtInitArray = 25;
constexpr int64_t kDtFiniArray = 26;
constexpr int64_t kDtInitArraySz = 27;
constexpr int64_t kDtFiniArraySz = 28;
constexpr int64_t kDtFlags = 30;
constexpr int64_t kDtFlags1 = 0x6ffffffbu;
constexpr int64_t kDtGnuHash = 0x6ffffef5u;

constexpr uint64_t kDfBindNow = 0x8u;
constexpr uint64_t kDf1Now = 0x1u;

constexpr uint16_t kShnUndef = 0;

// AArch64 dynamic relocation types used by libgame.so.
constexpr uint32_t kRAarch64Abs64 = 257;
constexpr uint32_t kRAarch64GlobDat = 1025;
constexpr uint32_t kRAarch64JumpSlot = 1026;
constexpr uint32_t kRAarch64Relative = 1027;

// Portable representation of a PT_LOAD segment.
struct Elf64LoadSegment {
    uint64_t vaddr = 0;
    uint64_t memsz = 0;
    uint64_t offset = 0;
    uint64_t filesz = 0;
    uint32_t flags = 0;
    uint64_t align = 0;
};

struct Elf64RelroSegment {
    bool present = false;
    uint64_t vaddr = 0;
    uint64_t memsz = 0;
};

// Portable representation of an ELF64 symbol entry (.dynsym).
struct Elf64Symbol {
    std::string name;
    uint64_t value = 0;
    uint64_t size = 0;
    uint8_t info = 0;
    uint16_t shndx = 0;

    bool IsDefined() const { return shndx != kShnUndef; }
};

// Portable representation of an Elf64_Rela entry.
struct Elf64Relocation {
    uint64_t offset = 0;
    uint32_t type = 0;
    uint32_t symIndex = 0;
    int64_t addend = 0;
    bool isPlt = false;
};

// Parsed metadata from an in-memory ELF64 AArch64 shared object.
struct Elf64Image {
    uint64_t minVaddr = 0;
    uint64_t totalSpan = 0;
    uint64_t maxAlign = 0x1000;
    bool bindNow = false;

    std::vector<Elf64LoadSegment> loadSegments;
    Elf64RelroSegment relro;
    std::vector<std::string> needed;
    std::vector<Elf64Symbol> symbols;
    std::vector<Elf64Relocation> relocations;

    // Virtual addresses (relative to load base) of .init_array / .fini_array tables.
    uint64_t initArrayVaddr = 0;
    uint64_t initArraySize = 0;
    uint64_t finiArrayVaddr = 0;
    uint64_t finiArraySize = 0;
};

// Parses ELF64 program headers, PT_DYNAMIC tables, .dynsym, and .rela.{dyn,plt}.
// Returns false and populates `error` on malformed or unsupported inputs.
bool ParseElf64Image(const uint8_t* data, size_t size, Elf64Image* out, std::string* error);

// Translates a virtual address inside any PT_LOAD segment to a file offset.
bool VaddrToFileOffset(const Elf64Image& image, uint64_t vaddr, uint64_t* outOffset);

// Looks up a defined symbol in `image.symbols` and returns its virtual address (relative to load base).
bool FindExportOffset(const Elf64Image& image, std::string_view name, uint64_t* outVaddr);

// Computes the 64-bit value to write for the four AArch64 relocation types.
bool ComputeRelocationValue(
    uint32_t type,
    uint64_t loadBase,
    uint64_t symAddr,
    int64_t addend,
    uint64_t* outValue,
    std::string* error);

// Returns a human-readable name for an AArch64 relocation type.
const char* RelocationTypeName(uint32_t type);

} // namespace inotia4::bridge::loader

#endif // INOTIA4_BRIDGE_LOADER_ELF64_IMAGE_H_
