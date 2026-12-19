#ifndef INOTIA4_BRIDGE_LOADER_SYMBOL_ROUTER_H_
#define INOTIA4_BRIDGE_LOADER_SYMBOL_ROUTER_H_

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace inotia4::bridge::loader {

enum class SymbolSource {
    kUnresolved = 0,
    kGlesShim,
    kBionicCompat,
    kSelfExport,
    kSystemFallback,
};

struct SymbolResolution {
    uintptr_t address = 0;
    SymbolSource source = SymbolSource::kUnresolved;
};

struct UnresolvedSymbolEntry {
    std::string name;
    uint32_t relocType = 0;
    size_t count = 0;
};

// Routes imported ELF symbol names across bridge layers in strict priority order:
//   1. gles_shim
//   2. bionic_compat
//   3. self exports (loaded .so)
//   4. system fallback (e.g. dlsym(RTLD_DEFAULT, sym))
class SymbolRouter {
public:
    using LookupFn = std::function<uintptr_t(std::string_view)>;

    void RegisterGlesShim(std::string name, uintptr_t address);
    void RegisterBionicCompat(std::string name, uintptr_t address);
    void SetSelfExportLookup(LookupFn fn);
    void SetSystemFallback(LookupFn fn);

    // Resolves a symbol name using the priority order above.
    SymbolResolution Resolve(std::string_view name) const;

    // Convenience helper to track unresolved imports during relocation.
    void RecordUnresolved(std::string_view name, uint32_t relocType);
    const std::vector<UnresolvedSymbolEntry>& UnresolvedSymbols() const;
    void ClearUnresolved();

private:
    std::unordered_map<std::string, uintptr_t> glesShim_;
    std::unordered_map<std::string, uintptr_t> bionicCompat_;
    LookupFn selfExportLookup_;
    LookupFn systemFallback_;
    std::vector<UnresolvedSymbolEntry> unresolved_;
};

const char* SymbolSourceName(SymbolSource source);

// Appends or increments an unresolved symbol record keyed by (name, relocType).
void RecordUnresolvedSymbol(
    std::vector<UnresolvedSymbolEntry>& list,
    std::string_view name,
    uint32_t relocType);

} // namespace inotia4::bridge::loader

#endif // INOTIA4_BRIDGE_LOADER_SYMBOL_ROUTER_H_
