#include "bridge/loader/elf64_image.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace inotia4::bridge::loader {
namespace {

constexpr size_t kElf64EhdrSize = 64;
constexpr size_t kElf64PhdrSize = 56;
constexpr size_t kElf64DynSize = 16;
constexpr size_t kElf64SymSize = 24;
constexpr size_t kElf64RelaSize = 24;

bool CheckRange(size_t totalSize, uint64_t offset, uint64_t len) {
    if (offset > totalSize) {
        return false;
    }
    return len <= (static_cast<uint64_t>(totalSize) - offset);
}

uint16_t ReadU16(const uint8_t* p) {
    uint16_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

uint32_t ReadU32(const uint8_t* p) {
    uint32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

uint64_t ReadU64(const uint8_t* p) {
    uint64_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

int64_t ReadI64(const uint8_t* p) {
    int64_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

void SetError(std::string* error, const char* msg) {
    if (error != nullptr) {
        *error = msg;
    }
}

bool IsPowerOfTwo(uint64_t v) {
    return v != 0 && (v & (v - 1)) == 0;
}

uint64_t AlignDown(uint64_t value, uint64_t align) {
    return value & ~(align - 1);
}

uint64_t AlignUp(uint64_t value, uint64_t align) {
    const uint64_t mask = align - 1;
    if (value > std::numeric_limits<uint64_t>::max() - mask) {
        return 0;
    }
    return (value + mask) & ~mask;
}

// Reads a null-terminated string from .dynstr within strict bounds.
bool ReadDynString(
    const uint8_t* data,
    size_t size,
    uint64_t strTabOff,
    uint64_t strSz,
    uint64_t nameOff,
    std::string* out) {
    if (nameOff >= strSz || !CheckRange(size, strTabOff, strSz)) {
        return false;
    }
    const char* start = reinterpret_cast<const char*>(data + strTabOff + nameOff);
    const size_t maxLen = static_cast<size_t>(strSz - nameOff);
    const void* nul = std::memchr(start, '\0', maxLen);
    if (nul == nullptr) {
        return false;
    }
    const size_t len = static_cast<size_t>(static_cast<const char*>(nul) - start);
    out->assign(start, len);
    return true;
}

// Determines .dynsym entry count from DT_HASH or DT_GNU_HASH without section headers.
bool DetermineSymbolCount(
    const uint8_t* data,
    size_t size,
    const Elf64Image& image,
    uint64_t hashVaddr,
    bool hasHash,
    uint64_t gnuHashVaddr,
    bool hasGnuHash,
    size_t* outCount,
    std::string* error) {
    if (hasHash) {
        uint64_t hashOff = 0;
        if (!VaddrToFileOffset(image, hashVaddr, &hashOff) || !CheckRange(size, hashOff, 8)) {
            SetError(error, "DT_HASH table out of bounds");
            return false;
        }
        // SysV hash header: uint32_t nbucket, uint32_t nchain (nchain == symbol count).
        *outCount = ReadU32(data + hashOff + 4);
        return true;
    }

    if (hasGnuHash) {
        uint64_t gnuOff = 0;
        if (!VaddrToFileOffset(image, gnuHashVaddr, &gnuOff) || !CheckRange(size, gnuOff, 16)) {
            SetError(error, "DT_GNU_HASH header out of bounds");
            return false;
        }
        const uint32_t nbuckets = ReadU32(data + gnuOff + 0);
        const uint32_t symoffset = ReadU32(data + gnuOff + 4);
        const uint32_t bloomSize = ReadU32(data + gnuOff + 8);
        const uint64_t bloomOff = gnuOff + 16;
        const uint64_t bloomBytes = static_cast<uint64_t>(bloomSize) * 8u;
        const uint64_t bucketsOff = bloomOff + bloomBytes;
        const uint64_t bucketsBytes = static_cast<uint64_t>(nbuckets) * 4u;
        if (!CheckRange(size, bloomOff, bloomBytes) || !CheckRange(size, bucketsOff, bucketsBytes)) {
            SetError(error, "DT_GNU_HASH buckets out of bounds");
            return false;
        }

        uint32_t maxSym = 0;
        for (uint32_t i = 0; i < nbuckets; ++i) {
            const uint32_t bucket = ReadU32(data + bucketsOff + static_cast<uint64_t>(i) * 4u);
            if (bucket > maxSym) {
                maxSym = bucket;
            }
        }
        if (maxSym < symoffset) {
            *outCount = symoffset;
            return true;
        }

        const uint64_t chainBaseOff = bucketsOff + bucketsBytes;
        uint32_t idx = maxSym;
        while (true) {
            const uint64_t chainEntryOff = chainBaseOff + static_cast<uint64_t>(idx - symoffset) * 4u;
            if (!CheckRange(size, chainEntryOff, 4)) {
                SetError(error, "DT_GNU_HASH chain out of bounds");
                return false;
            }
            const uint32_t hashVal = ReadU32(data + chainEntryOff);
            ++idx;
            if ((hashVal & 1u) != 0) {
                break;
            }
        }
        *outCount = idx;
        return true;
    }

    SetError(error, "Missing both DT_HASH and DT_GNU_HASH");
    return false;
}

bool ParseRelaTable(
    const uint8_t* data,
    size_t size,
    const Elf64Image& image,
    uint64_t relaVaddr,
    uint64_t relaSz,
    uint64_t relaEnt,
    bool isPlt,
    std::vector<Elf64Relocation>* outRelocs,
    std::string* error) {
    if (relaSz == 0) {
        return true;
    }
    if (relaEnt != kElf64RelaSize || (relaSz % relaEnt) != 0) {
        SetError(error, "Invalid DT_RELA entry size or table size");
        return false;
    }
    uint64_t relaOff = 0;
    if (!VaddrToFileOffset(image, relaVaddr, &relaOff) || !CheckRange(size, relaOff, relaSz)) {
        SetError(error, "RELA table out of bounds");
        return false;
    }
    const size_t count = static_cast<size_t>(relaSz / relaEnt);
    outRelocs->reserve(outRelocs->size() + count);
    for (size_t i = 0; i < count; ++i) {
        const uint8_t* entry = data + relaOff + i * kElf64RelaSize;
        Elf64Relocation rel;
        rel.offset = ReadU64(entry + 0);
        const uint64_t info = ReadU64(entry + 8);
        rel.symIndex = static_cast<uint32_t>(info >> 32);
        rel.type = static_cast<uint32_t>(info & 0xffffffffu);
        rel.addend = ReadI64(entry + 16);
        rel.isPlt = isPlt;
        outRelocs->push_back(rel);
    }
    return true;
}

} // namespace

bool ParseElf64Image(const uint8_t* data, size_t size, Elf64Image* out, std::string* error) {
    if (data == nullptr || out == nullptr || size < kElf64EhdrSize) {
        SetError(error, "ELF buffer is null or smaller than ELF64 header");
        return false;
    }
    if (data[0] != 0x7f || data[1] != 'E' || data[2] != 'L' || data[3] != 'F') {
        SetError(error, "Invalid ELF magic");
        return false;
    }
    if (data[4] != kElfClass64 || data[5] != kElfData2Lsb) {
        SetError(error, "Only ELF64 little-endian objects are supported");
        return false;
    }
    const uint16_t eType = ReadU16(data + 16);
    const uint16_t eMachine = ReadU16(data + 18);
    if (eType != kEtDyn) {
        SetError(error, "ELF object is not ET_DYN shared library");
        return false;
    }
    if (eMachine != kEmAarch64) {
        SetError(error, "ELF machine is not EM_AARCH64");
        return false;
    }

    const uint64_t ePhoff = ReadU64(data + 32);
    const uint16_t ePhentsize = ReadU16(data + 54);
    const uint16_t ePhnum = ReadU16(data + 56);
    if (ePhentsize != kElf64PhdrSize || ePhnum == 0) {
        SetError(error, "Invalid ELF64 program header table dimensions");
        return false;
    }
    const uint64_t phTableSize = static_cast<uint64_t>(ePhnum) * ePhentsize;
    if (!CheckRange(size, ePhoff, phTableSize)) {
        SetError(error, "ELF64 program header table out of bounds");
        return false;
    }

    Elf64Image image;
    bool hasDynamic = false;
    uint64_t dynOffset = 0;
    uint64_t dynFilesz = 0;

    uint64_t rawMinVaddr = std::numeric_limits<uint64_t>::max();
    uint64_t rawMaxVaddr = 0;
    uint64_t maxAlign = 0x1000;

    for (uint16_t i = 0; i < ePhnum; ++i) {
        const uint8_t* ph = data + ePhoff + static_cast<uint64_t>(i) * kElf64PhdrSize;
        const uint32_t pType = ReadU32(ph + 0);
        const uint32_t pFlags = ReadU32(ph + 4);
        const uint64_t pOffset = ReadU64(ph + 8);
        const uint64_t pVaddr = ReadU64(ph + 16);
        const uint64_t pFilesz = ReadU64(ph + 32);
        const uint64_t pMemsz = ReadU64(ph + 40);
        const uint64_t pAlign = ReadU64(ph + 48);

        if (pType == kPtLoad) {
            if (pFilesz > pMemsz) {
                SetError(error, "PT_LOAD has filesz > memsz");
                return false;
            }
            if (!CheckRange(size, pOffset, pFilesz)) {
                SetError(error, "PT_LOAD segment file range out of bounds");
                return false;
            }
            if (pVaddr > std::numeric_limits<uint64_t>::max() - pMemsz) {
                SetError(error, "PT_LOAD virtual address overflow");
                return false;
            }
            if (IsPowerOfTwo(pAlign) && pAlign > maxAlign) {
                maxAlign = pAlign;
            }
            rawMinVaddr = std::min(rawMinVaddr, pVaddr);
            rawMaxVaddr = std::max(rawMaxVaddr, pVaddr + pMemsz);
            image.loadSegments.push_back(Elf64LoadSegment{pVaddr, pMemsz, pOffset, pFilesz, pFlags, pAlign});
        } else if (pType == kPtDynamic) {
            if (!CheckRange(size, pOffset, pFilesz)) {
                SetError(error, "PT_DYNAMIC segment out of bounds");
                return false;
            }
            hasDynamic = true;
            dynOffset = pOffset;
            dynFilesz = pFilesz;
        } else if (pType == kPtGnuRelro) {
            image.relro = Elf64RelroSegment{true, pVaddr, pMemsz};
        }
    }

    if (image.loadSegments.empty()) {
        SetError(error, "ELF object contains no PT_LOAD segments");
        return false;
    }
    if (!hasDynamic) {
        SetError(error, "ELF object contains no PT_DYNAMIC segment");
        return false;
    }

    image.maxAlign = maxAlign;
    image.minVaddr = AlignDown(rawMinVaddr, maxAlign);
    const uint64_t alignedMax = AlignUp(rawMaxVaddr, maxAlign);
    if (alignedMax <= image.minVaddr) {
        SetError(error, "Invalid aligned virtual address span");
        return false;
    }
    image.totalSpan = alignedMax - image.minVaddr;

    // Parse PT_DYNAMIC entries.
    uint64_t strTabVaddr = 0;
    uint64_t strSz = 0;
    uint64_t symTabVaddr = 0;
    uint64_t symEnt = kElf64SymSize;
    uint64_t hashVaddr = 0;
    bool hasHash = false;
    uint64_t gnuHashVaddr = 0;
    bool hasGnuHash = false;
    uint64_t relaVaddr = 0;
    uint64_t relaSz = 0;
    uint64_t relaEnt = kElf64RelaSize;
    uint64_t jmpRelVaddr = 0;
    uint64_t pltRelSz = 0;
    uint64_t pltRelType = static_cast<uint64_t>(kDtRela);
    std::vector<uint64_t> neededOffsets;

    const size_t dynCount = static_cast<size_t>(dynFilesz / kElf64DynSize);
    for (size_t i = 0; i < dynCount; ++i) {
        const uint8_t* dyn = data + dynOffset + i * kElf64DynSize;
        const int64_t tag = ReadI64(dyn + 0);
        const uint64_t val = ReadU64(dyn + 8);
        if (tag == kDtNull) {
            break;
        }
        switch (tag) {
            case kDtNeeded: neededOffsets.push_back(val); break;
            case kDtStrTab: strTabVaddr = val; break;
            case kDtStrSz: strSz = val; break;
            case kDtSymTab: symTabVaddr = val; break;
            case kDtSymEnt: symEnt = val; break;
            case kDtHash: hashVaddr = val; hasHash = true; break;
            case kDtGnuHash: gnuHashVaddr = val; hasGnuHash = true; break;
            case kDtRela: relaVaddr = val; break;
            case kDtRelaSz: relaSz = val; break;
            case kDtRelaEnt: relaEnt = val; break;
            case kDtJmpRel: jmpRelVaddr = val; break;
            case kDtPltRelSz: pltRelSz = val; break;
            case kDtPltRel: pltRelType = val; break;
            case kDtInitArray: image.initArrayVaddr = val; break;
            case kDtInitArraySz: image.initArraySize = val; break;
            case kDtFiniArray: image.finiArrayVaddr = val; break;
            case kDtFiniArraySz: image.finiArraySize = val; break;
            case kDtFlags:
                if ((val & kDfBindNow) != 0) {
                    image.bindNow = true;
                }
                break;
            case kDtFlags1:
                if ((val & kDf1Now) != 0) {
                    image.bindNow = true;
                }
                break;
            default: break;
        }
    }

    if (symEnt != kElf64SymSize) {
        SetError(error, "Unsupported DT_SYMENT size");
        return false;
    }

    uint64_t strTabOff = 0;
    if (!VaddrToFileOffset(image, strTabVaddr, &strTabOff) || !CheckRange(size, strTabOff, strSz)) {
        SetError(error, "DT_STRTAB out of bounds");
        return false;
    }

    for (uint64_t nameOff : neededOffsets) {
        std::string libName;
        if (!ReadDynString(data, size, strTabOff, strSz, nameOff, &libName)) {
            SetError(error, "DT_NEEDED string offset out of bounds");
            return false;
        }
        image.needed.push_back(std::move(libName));
    }

    size_t symCount = 0;
    if (!DetermineSymbolCount(
            data, size, image, hashVaddr, hasHash, gnuHashVaddr, hasGnuHash, &symCount, error)) {
        return false;
    }

    uint64_t symTabOff = 0;
    const uint64_t symTableBytes = static_cast<uint64_t>(symCount) * kElf64SymSize;
    if (!VaddrToFileOffset(image, symTabVaddr, &symTabOff) || !CheckRange(size, symTabOff, symTableBytes)) {
        SetError(error, "DT_SYMTAB out of bounds");
        return false;
    }

    image.symbols.reserve(symCount);
    for (size_t i = 0; i < symCount; ++i) {
        const uint8_t* sym = data + symTabOff + i * kElf64SymSize;
        const uint32_t nameOff = ReadU32(sym + 0);
        Elf64Symbol entry;
        if (nameOff != 0) {
            if (!ReadDynString(data, size, strTabOff, strSz, nameOff, &entry.name)) {
                SetError(error, "Symbol name offset out of bounds");
                return false;
            }
        }
        entry.info = sym[4];
        entry.shndx = ReadU16(sym + 6);
        entry.value = ReadU64(sym + 8);
        entry.size = ReadU64(sym + 16);
        image.symbols.push_back(std::move(entry));
    }

    if (!ParseRelaTable(data, size, image, relaVaddr, relaSz, relaEnt, false, &image.relocations, error)) {
        return false;
    }
    if (pltRelSz > 0) {
        if (pltRelType != static_cast<uint64_t>(kDtRela)) {
            SetError(error, "Only DT_RELA is supported for DT_JMPREL");
            return false;
        }
        if (!ParseRelaTable(data, size, image, jmpRelVaddr, pltRelSz, kElf64RelaSize, true, &image.relocations, error)) {
            return false;
        }
    }

    *out = std::move(image);
    return true;
}

bool VaddrToFileOffset(const Elf64Image& image, uint64_t vaddr, uint64_t* outOffset) {
    if (outOffset == nullptr) {
        return false;
    }
    for (const auto& seg : image.loadSegments) {
        if (vaddr >= seg.vaddr && (vaddr - seg.vaddr) < seg.filesz) {
            *outOffset = seg.offset + (vaddr - seg.vaddr);
            return true;
        }
    }
    return false;
}

bool FindExportOffset(const Elf64Image& image, std::string_view name, uint64_t* outVaddr) {
    if (outVaddr == nullptr || name.empty()) {
        return false;
    }
    for (const auto& sym : image.symbols) {
        if (sym.IsDefined() && sym.name == name) {
            *outVaddr = sym.value;
            return true;
        }
    }
    return false;
}

bool ComputeRelocationValue(
    uint32_t type,
    uint64_t loadBase,
    uint64_t symAddr,
    int64_t addend,
    uint64_t* outValue,
    std::string* error) {
    if (outValue == nullptr) {
        SetError(error, "outValue is null");
        return false;
    }
    // Two's complement arithmetic matches the AArch64 ELF ABI formulas (B + A or S + A).
    const uint64_t addendBits = static_cast<uint64_t>(addend);
    switch (type) {
        case kRAarch64Relative:
            *outValue = loadBase + addendBits;
            return true;
        case kRAarch64GlobDat:
        case kRAarch64Abs64:
        case kRAarch64JumpSlot:
            *outValue = symAddr + addendBits;
            return true;
        default:
            SetError(error, "Unsupported AArch64 relocation type");
            return false;
    }
}

const char* RelocationTypeName(uint32_t type) {
    switch (type) {
        case kRAarch64Abs64: return "R_AARCH64_ABS64";
        case kRAarch64GlobDat: return "R_AARCH64_GLOB_DAT";
        case kRAarch64JumpSlot: return "R_AARCH64_JUMP_SLOT";
        case kRAarch64Relative: return "R_AARCH64_RELATIVE";
        default: return "R_AARCH64_UNKNOWN";
    }
}

} // namespace inotia4::bridge::loader
