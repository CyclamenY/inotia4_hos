#ifndef INOTIA4_BRIDGE_LOADER_ELF_LOADER_H_
#define INOTIA4_BRIDGE_LOADER_ELF_LOADER_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "bridge/loader/elf64_image.h"
#include "bridge/loader/symbol_router.h"

namespace inotia4::bridge::loader {

// Minimal userspace ELF64 AArch64 shared-object loader for HarmonyOS 6 (musl).
// Maps PT_LOAD segments into a single anonymous mmap region, relocates GOT/PLT
// strictly through `SymbolRouter` (never polluting the host global namespace),
// applies PT_GNU_RELRO protections, flushes AArch64 I-cache, and exposes
// DT_INIT_ARRAY / exported symbol invocation.
class ElfLoader {
public:
    ElfLoader() = default;
    ~ElfLoader();

    ElfLoader(const ElfLoader&) = delete;
    ElfLoader& operator=(const ElfLoader&) = delete;

    // Loads, relocates, protects, and flushes I-cache for an ELF64 AArch64 .so.
    // Does NOT execute DT_INIT_ARRAY automatically; call RunInitArray() once ready.
    bool LoadFromFile(const std::string& path, const SymbolRouter& router, std::string* error);
    bool LoadFromMemory(const uint8_t* data, size_t size, const SymbolRouter& router, std::string* error);

    // Executes DT_INIT_ARRAY constructors in forward order (idempotent).
    bool RunInitArray(std::string* error);

    // Executes DT_FINI_ARRAY destructors in reverse order (if init ran) and unmaps memory.
    void Unload();

    bool IsLoaded() const { return base_ != nullptr; }
    uintptr_t BaseAddress() const { return reinterpret_cast<uintptr_t>(base_); }
    size_t MappedSize() const { return mappedSize_; }

    // Finds a defined exported symbol (e.g. "JNI_OnLoad", "Java_*") by bare name.
    void* FindSymbol(std::string_view name) const;

    // Returns any unresolved symbols collected during the most recent Load* call.
    const std::vector<UnresolvedSymbolEntry>& UnresolvedSymbols() const { return unresolved_; }

private:
    bool RunFiniArray();

    Elf64Image image_;
    uint8_t* base_ = nullptr;
    size_t mappedSize_ = 0;
    bool initRan_ = false;
    std::vector<UnresolvedSymbolEntry> unresolved_;
};

// Default system fallback using dlsym(RTLD_DEFAULT, name).
uintptr_t ResolveSystemSymbolDefault(std::string_view name);

} // namespace inotia4::bridge::loader

#endif // INOTIA4_BRIDGE_LOADER_ELF_LOADER_H_
