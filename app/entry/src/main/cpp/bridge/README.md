# Compatibility Bridges

Module boundaries for the native compatibility bridges:

- `loader/` — Minimal AArch64 userspace ELF64 loader (`elf64_image`, `symbol_router`, `elf_loader`) for mapping `libgame.so`, applying relocations, protecting `PT_GNU_RELRO`, flushing I-cache, running `.init_array`, and looking up exports (see `docs/loader_and_abi.md`).
- `bionic_compat/` — Forwarding/adapters for the 10 Bionic symbols absent from HarmonyOS musl NDK, fake `__sF`/`stdin` stdio translation, anti-cheat stubs, and 8-byte-aligned `pthread_rwlock_t` mapping (see `docs/bionic_musl_symbols.md` and `docs/loader_and_abi.md`).
- `gles_shim/` — GLES 1.1 fixed-function → GLES 2.0/3.0 shim covering the 32 missing `gl*` imports (see `docs/gl_imports.md`).
- `jni_bridge/` — Minimal `JavaVM` / `JNIEnv` fake layer and offline bypass stubs (see `docs/jni_interfaces.md`).
- `audio/` — Audio bridge connecting the game's sound calls to HarmonyOS `OHAudio` via `stb_vorbis` (with a silent stub kept for unit tests).
