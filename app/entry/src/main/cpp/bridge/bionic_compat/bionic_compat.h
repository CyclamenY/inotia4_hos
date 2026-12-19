#ifndef INOTIA4_BRIDGE_BIONIC_COMPAT_BIONIC_COMPAT_H_
#define INOTIA4_BRIDGE_BIONIC_COMPAT_BIONIC_COMPAT_H_

#include "bridge/loader/symbol_router.h"

namespace inotia4::bridge::bionic_compat {

// Registers all Bionic -> HarmonyOS musl compatibility symbols into `router`:
// - 10 symbols missing from HarmonyOS 6 API 20 NDK sysroot
// - stdin + stdio wrappers translating fake Bionic __sF pointers to real musl FILE*
// - Anti-cheat/sandbox stubs (system, popen, pclose, kill)
// - 8-byte-aligned pthread_rwlock_t adapters for libunwind's 4-byte-aligned lock
void RegisterBionicCompatSymbols(loader::SymbolRouter& router);

} // namespace inotia4::bridge::bionic_compat

#endif // INOTIA4_BRIDGE_BIONIC_COMPAT_BIONIC_COMPAT_H_
