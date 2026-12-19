"""Analyze ELF shared libraries (focus: libgame.so) using HarmonyOS NDK LLVM tools.

Produces a JSON report of:
- ELF header metadata & DT_NEEDED dependencies
- Exported symbols (Java_*, JNI_OnLoad, JNI_OnUnload, etc.)
- Imported (undefined) dynamic symbols categorized by domain:
  GLES / EGL / Android NDK / Bionic-specific / pthread / C++ runtime / libc / libm / zlib / other
- Cross-check against HarmonyOS 6 API 20 NDK sysroot libraries to highlight
  missing or potentially ABI-incompatible symbols (Bionic -> musl).
- Interesting .rodata strings related to JNI classes/signatures/assets/audio/URLs.
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
from collections import defaultdict
from pathlib import Path

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent))

from tools.common import REPORT_DIR, UNPACK_DIR, find_llvm_tool, find_ndk_root


def run_cmd(cmd: list[str]) -> str:
    proc = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if proc.returncode != 0:
        raise RuntimeError(f"Command failed ({proc.returncode}): {' '.join(cmd)}\n{proc.stderr}")
    return proc.stdout


def parse_dynamic_symbols(readelf_bin: str, so_path: Path) -> tuple[list[dict], list[dict]]:
    out = run_cmd([readelf_bin, "--dyn-syms", "--wide", str(so_path)])
    imports: list[dict] = []
    exports: list[dict] = []
    # Example:
    #   123: 0000000000000000     0 FUNC    GLOBAL DEFAULT  UND glDrawArrays
    pat = re.compile(
        r"^\s*\d+:\s+([0-9a-fA-F]+)\s+(\d+)\s+(\S+)\s+(\S+)\s+(\S+)\s+(\S+)\s*(.*)$"
    )
    for line in out.splitlines():
        m = pat.match(line)
        if not m:
            continue
        addr, size, sym_type, bind, vis, ndx, name = m.groups()
        name = name.strip()
        if not name:
            continue
        # Strip symbol version suffixes like @LIBC for matching while keeping raw.
        base_name = name.split("@", 1)[0]
        entry = {
            "name": base_name,
            "raw_name": name,
            "type": sym_type,
            "bind": bind,
            "vis": vis,
            "ndx": ndx,
            "size": int(size),
            "addr": f"0x{addr}",
        }
        if ndx == "UND":
            imports.append(entry)
        elif bind in ("GLOBAL", "WEAK") and sym_type in ("FUNC", "OBJECT", "IFUNC", "COMMON"):
            exports.append(entry)
    return imports, exports


def parse_header_and_dynamic(readelf_bin: str, so_path: Path) -> dict:
    hdr_out = run_cmd([readelf_bin, "--file-header", str(so_path)])
    dyn_out = run_cmd([readelf_bin, "--dynamic", str(so_path)])

    header_info: dict[str, str] = {}
    for line in hdr_out.splitlines():
        if ":" in line:
            k, v = line.split(":", 1)
            k = k.strip()
            if k in ("Class", "Data", "OS/ABI", "ABI Version", "Type", "Machine", "Flags"):
                header_info[k] = v.strip()

    needed: list[str] = []
    soname = ""
    runpath: list[str] = []
    for line in dyn_out.splitlines():
        m_needed = re.search(r"\(NEEDED\).*Shared library:\s*\[([^\]]+)\]", line)
        if m_needed:
            needed.append(m_needed.group(1))
        m_soname = re.search(r"\(SONAME\).*Library soname:\s*\[([^\]]+)\]", line)
        if m_soname:
            soname = m_soname.group(1)
        m_rpath = re.search(r"\((?:RPATH|RUNPATH)\).*:\s*\[([^\]]+)\]", line)
        if m_rpath:
            runpath.append(m_rpath.group(1))

    return {
        "header": header_info,
        "soname": soname,
        "needed": needed,
        "runpath": runpath,
    }


def parse_reloc_stats(readelf_bin: str, so_path: Path) -> dict[str, int]:
    out = run_cmd([readelf_bin, "--relocs", "--wide", str(so_path)])
    counts: dict[str, int] = defaultdict(int)
    for line in out.splitlines():
        m = re.match(r"^[0-9a-fA-F]+\s+[0-9a-fA-F]+\s+(\S+)", line.strip())
        if m and m.group(1) != "Type":
            counts[m.group(1)] += 1
    return dict(sorted(counts.items(), key=lambda kv: (-kv[1], kv[0])))


BIONIC_SPECIFIC_NAMES = {
    "__sF",
    "__errno",
    "__system_property_get",
    "__system_property_find",
    "__system_property_read",
    "__register_atfork",
    "__gnu_Unwind_Find_exidx",
    "__stack_chk_fail",
    "__stack_chk_guard",
    "__assert2",
    "__libc_init",
    "__ctype_get_mb_cur_max",
    "_tolower_tab_",
    "_toupper_tab_",
    "_ctype_",
    "bsd_signal",
    "__memmove_chk",
    "__memcpy_chk",
    "__memset_chk",
    "__strlen_chk",
    "__strcpy_chk",
    "__strncpy_chk",
    "__strcat_chk",
    "__strncat_chk",
    "__strchr_chk",
    "__strrchr_chk",
    "__sprintf_chk",
    "__snprintf_chk",
    "__vsnprintf_chk",
    "__vsprintf_chk",
    "__FD_SET_chk",
    "__FD_ISSET_chk",
    "__FD_CLR_chk",
    "__open_2",
    "__read_chk",
    "__write_chk",
    "__fgets_chk",
    "__fread_chk",
    "__fwrite_chk",
    "__recvfrom_chk",
    "__sendto_chk",
    "android_set_abort_message",
    "gettid",
    "arc4random",
    "arc4random_buf",
    "strlcpy",
    "strlcat",
}

LIBM_PREFIXES = (
    "sin", "cos", "tan", "asin", "acos", "atan", "sinh", "cosh", "tanh",
    "exp", "log", "pow", "sqrt", "cbrt", "hypot", "ceil", "floor", "round",
    "trunc", "rint", "fabs", "fmod", "modf", "frexp", "ldexp", "isnan", "isinf",
    "finite", "copysign", "scalbn",
)


def categorize_symbol(name: str) -> str:
    if name.startswith("gl") and (len(name) > 2 and name[2].isupper()):
        return "gles"
    if name.startswith("egl") and (len(name) > 3 and name[3].isupper()):
        return "egl"
    if name.startswith("__android_log_"):
        return "android_log"
    if name.startswith(("AAsset", "ALooper", "ASensor", "AConfiguration", "ANativeWindow", "AInput", "AMotionEvent", "AKeyEvent")):
        return "android_ndk"
    if name.startswith(("SL_", "slCreateEngine")):
        return "opensles"
    if name in BIONIC_SPECIFIC_NAMES or name.startswith(("__android_", "__system_property_", "__bionic_", "__gnu_")):
        return "bionic_abi"
    if name.endswith("_chk") and name.startswith("__"):
        return "bionic_chk"
    if name.startswith(("pthread_", "sem_")):
        return "pthread"
    if name.startswith(("_Z", "__cxa_", "__gxx_", "__dynamic_cast", "__aeabi_", "__Unwind_", "_Unwind_")):
        return "cpp_runtime"
    if name in ("dlopen", "dlsym", "dlclose", "dlerror", "dladdr", "dl_iterate_phdr"):
        return "dlfcn"
    if name in ("socket", "connect", "bind", "listen", "accept", "send", "sendto", "recv", "recvfrom",
                "setsockopt", "getsockopt", "getsockname", "getpeername", "shutdown", "getaddrinfo",
                "freeaddrinfo", "gethostbyname", "inet_addr", "inet_ntoa", "inet_pton", "inet_ntop",
                "select", "poll", "fcntl", "ioctl"):
        return "network"
    if name in ("inflate", "inflateInit_", "inflateInit2_", "inflateEnd", "deflate", "deflateInit_",
                "deflateInit2_", "deflateEnd", "uncompress", "compress", "compress2", "crc32", "adler32",
                "gzopen", "gzread", "gzwrite", "gzclose", "zError"):
        return "zlib"
    if name.startswith(("ov_", "ogg_", "vorbis_")):
        return "ogg_vorbis"
    if name in ("malloc", "calloc", "realloc", "free", "memalign", "posix_memalign", "aligned_alloc",
                "mmap", "munmap", "mprotect", "sbrk", "brk"):
        return "memory"
    if name in ("open", "close", "read", "write", "lseek", "fstat", "stat", "lstat", "mkdir", "rmdir",
                "unlink", "rename", "access", "opendir", "readdir", "closedir", "getcwd", "chdir",
                "fopen", "fclose", "fread", "fwrite", "fseek", "ftell", "fflush", "feof", "ferror",
                "fgets", "fputs", "fprintf", "vfprintf", "fputc", "fgetc", "fileno", "freopen",
                "remove", "clearerr", "ungetc", "setvbuf", "tmpfile", "fsync", "truncate", "ftruncate",
                "statfs", "chmod", "utime", "utimes"):
        return "filesystem_io"
    if name.startswith(LIBM_PREFIXES) and name not in ("fopen", "log"):
        # Careful: avoid false positives like 'fopen' or 'localtime'
        if re.match(r"^(?:a?(?:sin|cos|tan)h?|exp2?|log(?:2|10)?|pow|sqrt|cbrt|hypot|ceil|floor|round|lround|llround|trunc|rint|lrint|fabs|fmod|modf|frexp|ldexp|isnan|isinf|isfinite|finite|copysign|scalbn|fmax|fmin|remainder)[fl]?$", name):
            return "libm"
    if name in ("time", "gettimeofday", "clock_gettime", "clock", "gmtime", "localtime", "mktime",
                "strftime", "difftime", "nanosleep", "usleep", "sleep", "tzset"):
        return "time"
    if name.startswith(("str", "wcs", "mem", "is", "to")) and len(name) <= 16:
        return "string_ctype"
    if name in ("printf", "vprintf", "sprintf", "vsprintf", "snprintf", "vsnprintf", "sscanf", "vsscanf",
                "puts", "putchar", "perror", "atoi", "atol", "atoll", "atof", "strtol", "strtoul",
                "strtoll", "strtoull", "strtod", "strtof", "qsort", "bsearch", "rand", "srand",
                "abort", "exit", "_exit", "atexit", "getenv", "setenv", "signal", "sigaction",
                "sigemptyset", "sigaddset", "sigprocmask", "setjmp", "longjmp", "_setjmp", "_longjmp",
                "getpid", "getppid", "getuid", "geteuid", "kill", "raise", "sysconf", "syscall",
                "sched_yield", "uname", "errno", "strerror", "strerror_r"):
        return "libc_core"
    return "other"


def collect_ndk_exports(readelf_bin: str) -> dict[str, set[str]]:
    """Scan HarmonyOS 6 NDK aarch64-linux-ohos sysroot libraries for exported symbols."""
    ndk = find_ndk_root()
    if not ndk:
        return {}
    lib_dir = ndk / "sysroot" / "usr" / "lib" / "aarch64-linux-ohos"
    if not lib_dir.is_dir():
        return {}

    target_libs = [
        "libc.so",
        "libm.so",
        "libdl.so",
        "libpthread.so",
        "libGLESv3.so",
        "libGLESv2.so",
        "libEGL.so",
        "libz.so",
        "libhilog_ndk.z.so",
        "libnative_window.so",
        "librawfile.z.so",
        "libohaudio.so",
    ]
    lib_exports: dict[str, set[str]] = {}
    for lib_name in target_libs:
        lib_path = lib_dir / lib_name
        if not lib_path.is_file():
            continue
        try:
            _, exports = parse_dynamic_symbols(readelf_bin, lib_path)
            lib_exports[lib_name] = {e["name"] for e in exports}
        except Exception:
            continue
    return lib_exports


def extract_interesting_strings(so_path: Path) -> dict[str, list[str]]:
    data = so_path.read_bytes()
    ascii_strings = [m.group(0).decode("ascii", errors="ignore") for m in re.finditer(rb"[\x20-\x7e]{4,}", data)]
    uniq = sorted(set(ascii_strings))

    jni_classes = sorted({s for s in uniq if re.match(r"^(?:com/com2us|com/google|com/facebook|com/tapjoy|android/|java/)[A-Za-z0-9_/$]+$", s)})
    jni_sigs = sorted({s for s in uniq if re.match(r"^\([\[ZBCSIJFDL;/A-Za-z0-9_$]*\)[VZBSCIJFDL\[][A-Za-z0-9_/$;]*$", s)})
    asset_hints = sorted({s for s in uniq if re.search(r"\.(?:dat|ogg|png|jpg|jpeg|mp3|wav|xml|txt|ini|cfg|json|bin|tbl|map|spr)$", s, re.I) and len(s) < 100})
    so_hints = sorted({s for s in uniq if s.endswith(".so") and len(s) < 64})
    gl_strings = sorted({s for s in uniq if re.match(r"^GL_(?:OES|EXT|IMG|KHR|ARB)_", s)})
    log_tags = sorted({s for s in uniq if re.search(r"inotia|com2us|wrapper|billing|purchase|admob|tapjoy|hive|hub|c2s", s, re.I) and len(s) < 100})

    return {
        "jni_classes": jni_classes,
        "jni_signatures": jni_sigs,
        "asset_hints": asset_hints[:200],
        "asset_hints_total": len(asset_hints),
        "so_hints": so_hints,
        "gl_extensions": gl_strings,
        "interesting_tags": log_tags[:200],
        "interesting_tags_total": len(log_tags),
    }


def analyze_so(so_path: Path, readelf_bin: str, ndk_exports: dict[str, set[str]]) -> dict:
    meta = parse_header_and_dynamic(readelf_bin, so_path)
    imports, exports = parse_dynamic_symbols(readelf_bin, so_path)
    reloc_stats = parse_reloc_stats(readelf_bin, so_path)

    categorized_imports: dict[str, list[str]] = defaultdict(list)
    symbol_ndk_match: dict[str, list[str]] = {}
    missing_in_ndk: list[dict] = []

    for sym in sorted(imports, key=lambda s: s["name"]):
        name = sym["name"]
        cat = categorize_symbol(name)
        categorized_imports[cat].append(name)
        matches = sorted(lib for lib, syms in ndk_exports.items() if name in syms)
        symbol_ndk_match[name] = matches
        if not matches and sym["bind"] == "GLOBAL":
            missing_in_ndk.append({"name": name, "raw_name": sym["raw_name"], "category": cat, "type": sym["type"]})

    jni_exports = sorted(
        [e["name"] for e in exports if e["name"].startswith("Java_") or e["name"] in ("JNI_OnLoad", "JNI_OnUnload")]
    )
    other_exports_sample = sorted(
        [e["name"] for e in exports if not e["name"].startswith("Java_") and e["name"] not in ("JNI_OnLoad", "JNI_OnUnload")]
    )

    strings_info = extract_interesting_strings(so_path)

    return {
        "file": so_path.name,
        "rel_path": str(so_path),
        "size_bytes": so_path.stat().st_size,
        "metadata": meta,
        "reloc_stats": reloc_stats,
        "import_count": len(imports),
        "export_count": len(exports),
        "jni_exports": jni_exports,
        "other_exports_count": len(other_exports_sample),
        "other_exports_sample": other_exports_sample[:80],
        "imports_by_category": {k: sorted(set(v)) for k, v in sorted(categorized_imports.items())},
        "missing_in_ndk_sysroot": missing_in_ndk,
        "symbol_ndk_match": symbol_ndk_match,
        "strings": strings_info,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Analyze .so libraries extracted from XAPK.")
    parser.add_argument("--unpacked", default=str(UNPACK_DIR), help="Unpacked directory root.")
    args = parser.parse_args()

    readelf_bin = find_llvm_tool("llvm-readelf")
    if not readelf_bin:
        raise RuntimeError("llvm-readelf not found. Ensure DevEco Studio NDK is installed.")
    print(f"[elf] Using {readelf_bin}")

    unpacked = Path(args.unpacked).resolve()
    so_files = sorted(unpacked.rglob("*.so"))
    if not so_files:
        raise FileNotFoundError(f"No .so files found under {unpacked}")

    print("[elf] Scanning HarmonyOS 6 NDK aarch64-linux-ohos sysroot exports...")
    ndk_exports = collect_ndk_exports(readelf_bin)
    print(f"[elf] Indexed {len(ndk_exports)} NDK stub libraries.")

    results = []
    for so_path in so_files:
        # Store relative path inside unpacked dir for clean non-absolute reports
        rel = so_path.relative_to(unpacked).as_posix()
        print(f"[elf] Analyzing {rel} ({so_path.stat().st_size / 1048576:.2f} MB)...")
        info = analyze_so(so_path, readelf_bin, ndk_exports)
        info["rel_path"] = rel
        results.append(info)
        print(
            f"      arch={info['metadata']['header'].get('Machine', '?')}, "
            f"imports={info['import_count']}, exports={info['export_count']}, "
            f"gles={len(info['imports_by_category'].get('gles', []))}, "
            f"jni_exports={len(info['jni_exports'])}, "
            f"missing_in_ndk={len(info['missing_in_ndk_sysroot'])}"
        )

    REPORT_DIR.mkdir(parents=True, exist_ok=True)
    out_path = REPORT_DIR / "elf_report.json"
    out_path.write_text(
        json.dumps(
            {
                "ndk_libs_indexed": {k: len(v) for k, v in sorted(ndk_exports.items())},
                "libraries": results,
            },
            indent=2,
            ensure_ascii=False,
        ),
        encoding="utf-8",
    )
    print(f"[elf] Report saved to {out_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
