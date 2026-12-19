#include "bridge/loader/elf_loader.h"

#include <dlfcn.h>
#include <hilog/log.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <limits>

#undef LOG_DOMAIN
#undef LOG_TAG
#define LOG_DOMAIN 0x0000
#define LOG_TAG "Inotia4Loader"

namespace inotia4::bridge::loader {
namespace {

void SetError(std::string* error, const std::string& msg) {
    if (error != nullptr) {
        *error = msg;
    }
}

#if defined(__aarch64__)
uintptr_t AlignDownPage(uintptr_t addr, size_t pageSize) {
    return addr & ~(static_cast<uintptr_t>(pageSize) - 1u);
}

uintptr_t AlignUpPage(uintptr_t addr, size_t pageSize) {
    const uintptr_t mask = static_cast<uintptr_t>(pageSize) - 1u;
    if (addr > std::numeric_limits<uintptr_t>::max() - mask) {
        return 0;
    }
    return (addr + mask) & ~mask;
}

int ElfFlagsToProt(uint32_t flags) {
    int prot = 0;
    if ((flags & kPfR) != 0) prot |= PROT_READ;
    if ((flags & kPfW) != 0) prot |= PROT_WRITE;
    if ((flags & kPfX) != 0) prot |= PROT_EXEC;
    return prot;
}

bool ValidateArrayTable(
    const Elf64Image& image,
    size_t mappedSize,
    uint64_t arrayVaddr,
    uint64_t arraySize,
    size_t* outOffset,
    size_t* outCount) {
    if (arrayVaddr == 0 || arraySize < sizeof(uint64_t)) {
        *outOffset = 0;
        *outCount = 0;
        return true;
    }
    if (arrayVaddr < image.minVaddr) {
        return false;
    }
    const uint64_t relOff = arrayVaddr - image.minVaddr;
    const size_t count = static_cast<size_t>(arraySize / sizeof(uint64_t));
    const uint64_t byteSpan = static_cast<uint64_t>(count) * sizeof(uint64_t);
    if (relOff > mappedSize || byteSpan > (static_cast<uint64_t>(mappedSize) - relOff)) {
        return false;
    }
    *outOffset = static_cast<size_t>(relOff);
    *outCount = count;
    return true;
}
#endif

} // namespace

uintptr_t ResolveSystemSymbolDefault(std::string_view name) {
    if (name.empty()) {
        return 0;
    }
    const std::string zname(name);
    return reinterpret_cast<uintptr_t>(dlsym(RTLD_DEFAULT, zname.c_str()));
}

ElfLoader::~ElfLoader() {
    Unload();
}

bool ElfLoader::LoadFromFile(const std::string& path, const SymbolRouter& router, std::string* error) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) {
        SetError(error, "Failed to open ELF file: " + path);
        return false;
    }
    const std::streamsize fileSize = ifs.tellg();
    if (fileSize <= 0) {
        SetError(error, "ELF file is empty or unreadable: " + path);
        return false;
    }
    ifs.seekg(0, std::ios::beg);
    std::vector<uint8_t> buffer(static_cast<size_t>(fileSize));
    if (!ifs.read(reinterpret_cast<char*>(buffer.data()), fileSize)) {
        SetError(error, "Failed to read ELF file: " + path);
        return false;
    }
    return LoadFromMemory(buffer.data(), buffer.size(), router, error);
}

bool ElfLoader::LoadFromMemory(
    const uint8_t* data,
    size_t size,
    const SymbolRouter& router,
    std::string* error) {
    Unload();
    unresolved_.clear();

    Elf64Image parsed;
    if (!ParseElf64Image(data, size, &parsed, error)) {
        return false;
    }

#if !defined(__aarch64__)
    (void)router;
    OH_LOG_WARN(LOG_APP, "ElfLoader parsed %{public}zu bytes (%{public}zu symbols), but cannot execute AArch64 .so on non-ARM64 ABI",
                size, parsed.symbols.size());
    SetError(error, "Loading ARM64 libgame.so requires an ARM64 target");
    return false;
#else
    const long sysPage = sysconf(_SC_PAGESIZE);
    const size_t pageSize = (sysPage > 0) ? static_cast<size_t>(sysPage) : 4096u;
    const size_t mapAlign = std::max(pageSize, static_cast<size_t>(parsed.maxAlign));
    const size_t span = static_cast<size_t>(AlignUpPage(static_cast<uintptr_t>(parsed.totalSpan), mapAlign));
    if (span == 0) {
        SetError(error, "ELF mapped span overflow");
        return false;
    }

    // Step 1: Reserve one contiguous RW anonymous region covering all PT_LOAD segments.
    void* mapping = mmap(nullptr, span, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mapping == MAP_FAILED) {
        SetError(error, std::string("mmap failed: ") + std::strerror(errno));
        return false;
    }

    auto* base = static_cast<uint8_t*>(mapping);
    const uintptr_t loadBase = reinterpret_cast<uintptr_t>(base) - static_cast<uintptr_t>(parsed.minVaddr);

    // Step 2: Copy PT_LOAD file contents; remaining .bss bytes are already zeroed by anonymous mmap.
    for (const auto& seg : parsed.loadSegments) {
        const size_t dstOff = static_cast<size_t>(seg.vaddr - parsed.minVaddr);
        if (seg.filesz > 0) {
            std::memcpy(base + dstOff, data + seg.offset, static_cast<size_t>(seg.filesz));
        }
    }

    // Step 3: Apply all .rela.dyn and .rela.plt relocations (BIND_NOW; no lazy PLT stubs).
    for (const auto& rel : parsed.relocations) {
        if (rel.offset < parsed.minVaddr || (rel.offset - parsed.minVaddr) + sizeof(uint64_t) > span) {
            munmap(mapping, span);
            SetError(error, "Relocation offset outside mapped ELF image");
            return false;
        }

        uint64_t symAddr = 0;
        if (rel.type != kRAarch64Relative) {
            if (rel.symIndex >= parsed.symbols.size()) {
                munmap(mapping, span);
                SetError(error, "Relocation symbol index out of range");
                return false;
            }
            const auto& sym = parsed.symbols[rel.symIndex];
            if (sym.IsDefined()) {
                // Locally defined symbols inside libgame.so resolve relative to loadBase.
                symAddr = loadBase + sym.value;
            } else {
                const SymbolResolution res = router.Resolve(sym.name);
                if (res.source == SymbolSource::kUnresolved || res.address == 0) {
                    RecordUnresolvedSymbol(unresolved_, sym.name, rel.type);
                    continue;
                }
                symAddr = static_cast<uint64_t>(res.address);
            }
        }

        uint64_t value = 0;
        if (!ComputeRelocationValue(rel.type, loadBase, symAddr, rel.addend, &value, error)) {
            munmap(mapping, span);
            return false;
        }
        std::memcpy(base + static_cast<size_t>(rel.offset - parsed.minVaddr), &value, sizeof(value));
    }

    if (!unresolved_.empty()) {
        for (const auto& entry : unresolved_) {
            OH_LOG_ERROR(LOG_APP,
                         "Unresolved symbol: %{public}s (type=%{public}s, count=%{public}zu)",
                         entry.name.c_str(),
                         RelocationTypeName(entry.relocType),
                         entry.count);
        }
        munmap(mapping, span);
        SetError(error, "Unresolved dynamic symbols (" + std::to_string(unresolved_.size()) + ")");
        return false;
    }

    // Step 4: Apply final page permissions per PT_LOAD segment, then tighten PT_GNU_RELRO to R.
    for (const auto& seg : parsed.loadSegments) {
        const uintptr_t segStart = AlignDownPage(
            reinterpret_cast<uintptr_t>(base) + static_cast<uintptr_t>(seg.vaddr - parsed.minVaddr),
            pageSize);
        const uintptr_t segEnd = AlignUpPage(
            reinterpret_cast<uintptr_t>(base) + static_cast<uintptr_t>((seg.vaddr - parsed.minVaddr) + seg.memsz),
            pageSize);
        const int prot = ElfFlagsToProt(seg.flags);
        if (mprotect(reinterpret_cast<void*>(segStart), segEnd - segStart, prot) != 0) {
            OH_LOG_ERROR(LOG_APP, "mprotect failed for PT_LOAD at %{public}p: %{public}s",
                         reinterpret_cast<void*>(segStart), std::strerror(errno));
            munmap(mapping, span);
            SetError(error, std::string("mprotect failed for PT_LOAD: ") + std::strerror(errno));
            return false;
        }

        // Step 5: Flush ARM64 instruction cache after writing code bytes, before execution.
        if ((seg.flags & kPfX) != 0) {
            __builtin___clear_cache(reinterpret_cast<char*>(segStart), reinterpret_cast<char*>(segEnd));
        }
    }

    if (parsed.relro.present && parsed.relro.memsz > 0) {
        const uintptr_t relroStart = AlignDownPage(
            reinterpret_cast<uintptr_t>(base) + static_cast<uintptr_t>(parsed.relro.vaddr - parsed.minVaddr),
            pageSize);
        const uintptr_t relroEnd = AlignUpPage(
            reinterpret_cast<uintptr_t>(base) + static_cast<uintptr_t>((parsed.relro.vaddr - parsed.minVaddr) + parsed.relro.memsz),
            pageSize);
        if (mprotect(reinterpret_cast<void*>(relroStart), relroEnd - relroStart, PROT_READ) != 0) {
            OH_LOG_WARN(LOG_APP, "mprotect(PROT_READ) failed for PT_GNU_RELRO: %{public}s", std::strerror(errno));
        }
    }

    image_ = std::move(parsed);
    base_ = base;
    mappedSize_ = span;
    initRan_ = false;
    OH_LOG_INFO(LOG_APP,
                "Loaded ELF64 AArch64 image at base=%{public}p span=0x%{public}zx relocs=%{public}zu",
                base_, mappedSize_, image_.relocations.size());
    return true;
#endif
}

bool ElfLoader::RunInitArray(std::string* error) {
    if (base_ == nullptr) {
        SetError(error, "ELF image is not loaded");
        return false;
    }
    if (initRan_) {
        return true;
    }
#if !defined(__aarch64__)
    SetError(error, "Cannot execute DT_INIT_ARRAY on non-ARM64 ABI");
    return false;
#else
    using InitFn = void (*)();
    size_t tableOff = 0;
    size_t count = 0;
    if (!ValidateArrayTable(image_, mappedSize_, image_.initArrayVaddr, image_.initArraySize, &tableOff, &count)) {
        SetError(error, "DT_INIT_ARRAY outside mapped image");
        return false;
    }
    if (count > 0) {
        const auto* table = reinterpret_cast<const uint64_t*>(base_ + tableOff);
        for (size_t i = 0; i < count; ++i) {
            const uint64_t fnAddr = table[i];
            if (fnAddr == 0 || fnAddr == static_cast<uint64_t>(-1)) {
                continue;
            }
            OH_LOG_INFO(LOG_APP, "Calling init_array[%{public}zu] at 0x%{public}llx",
                        i, static_cast<unsigned long long>(fnAddr));
            reinterpret_cast<InitFn>(static_cast<uintptr_t>(fnAddr))();
        }
    }
    initRan_ = true;
    return true;
#endif
}

bool ElfLoader::RunFiniArray() {
#if defined(__aarch64__)
    if (!initRan_ || base_ == nullptr) {
        return true;
    }
    using FiniFn = void (*)();
    size_t tableOff = 0;
    size_t count = 0;
    if (ValidateArrayTable(image_, mappedSize_, image_.finiArrayVaddr, image_.finiArraySize, &tableOff, &count) &&
        count > 0) {
        const auto* table = reinterpret_cast<const uint64_t*>(base_ + tableOff);
        for (size_t i = count; i > 0; --i) {
            const uint64_t fnAddr = table[i - 1];
            if (fnAddr == 0 || fnAddr == static_cast<uint64_t>(-1)) {
                continue;
            }
            reinterpret_cast<FiniFn>(static_cast<uintptr_t>(fnAddr))();
        }
    }
    initRan_ = false;
#endif
    return true;
}

void ElfLoader::Unload() {
    if (base_ != nullptr) {
        RunFiniArray();
        munmap(base_, mappedSize_);
        base_ = nullptr;
        mappedSize_ = 0;
        image_ = Elf64Image{};
    }
}

void* ElfLoader::FindSymbol(std::string_view name) const {
    if (base_ == nullptr) {
        return nullptr;
    }
    uint64_t vaddr = 0;
    if (!FindExportOffset(image_, name, &vaddr)) {
        return nullptr;
    }
    return base_ + static_cast<size_t>(vaddr - image_.minVaddr);
}

} // namespace inotia4::bridge::loader
