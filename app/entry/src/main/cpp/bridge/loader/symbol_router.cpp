#include "bridge/loader/symbol_router.h"

namespace inotia4::bridge::loader {

void SymbolRouter::RegisterGlesShim(std::string name, uintptr_t address) {
    glesShim_[std::move(name)] = address;
}

void SymbolRouter::RegisterBionicCompat(std::string name, uintptr_t address) {
    bionicCompat_[std::move(name)] = address;
}

void SymbolRouter::SetSelfExportLookup(LookupFn fn) {
    selfExportLookup_ = std::move(fn);
}

void SymbolRouter::SetSystemFallback(LookupFn fn) {
    systemFallback_ = std::move(fn);
}

SymbolResolution SymbolRouter::Resolve(std::string_view name) const {
    const std::string key(name);
    if (auto it = glesShim_.find(key); it != glesShim_.end()) {
        return SymbolResolution{it->second, SymbolSource::kGlesShim};
    }
    if (auto it = bionicCompat_.find(key); it != bionicCompat_.end()) {
        return SymbolResolution{it->second, SymbolSource::kBionicCompat};
    }
    if (selfExportLookup_) {
        const uintptr_t addr = selfExportLookup_(name);
        if (addr != 0) {
            return SymbolResolution{addr, SymbolSource::kSelfExport};
        }
    }
    if (systemFallback_) {
        const uintptr_t addr = systemFallback_(name);
        if (addr != 0) {
            return SymbolResolution{addr, SymbolSource::kSystemFallback};
        }
    }
    return SymbolResolution{0, SymbolSource::kUnresolved};
}

void SymbolRouter::RecordUnresolved(std::string_view name, uint32_t relocType) {
    RecordUnresolvedSymbol(unresolved_, name, relocType);
}

const std::vector<UnresolvedSymbolEntry>& SymbolRouter::UnresolvedSymbols() const {
    return unresolved_;
}

void SymbolRouter::ClearUnresolved() {
    unresolved_.clear();
}

void RecordUnresolvedSymbol(
    std::vector<UnresolvedSymbolEntry>& list,
    std::string_view name,
    uint32_t relocType) {
    for (auto& entry : list) {
        if (entry.name == name && entry.relocType == relocType) {
            ++entry.count;
            return;
        }
    }
    list.push_back(UnresolvedSymbolEntry{std::string(name), relocType, 1});
}

const char* SymbolSourceName(SymbolSource source) {
    switch (source) {
        case SymbolSource::kGlesShim: return "gles_shim";
        case SymbolSource::kBionicCompat: return "bionic_compat";
        case SymbolSource::kSelfExport: return "self_export";
        case SymbolSource::kSystemFallback: return "system_fallback";
        case SymbolSource::kUnresolved:
        default: return "unresolved";
    }
}

} // namespace inotia4::bridge::loader
