"""Shared paths and tool discovery helpers for Inotia 4 HarmonyOS porting scripts."""

from __future__ import annotations

import os
import shutil
from collections.abc import Callable, Mapping
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
WORK_DIR = REPO_ROOT / ".work"
UNPACK_DIR = WORK_DIR / "unpacked"
REPORT_DIR = WORK_DIR / "reports"
DOCS_DIR = REPO_ROOT / "docs"
APP_DIR = REPO_ROOT / "app"

DEFAULT_BUNDLE_NAME = "com.cyclameny.inotia4"
DEFAULT_ABILITY_NAME = "EntryAbility"
DEFAULT_SIGNED_HAP = (
    APP_DIR / "entry" / "build" / "default" / "outputs" / "default" / "entry-default-signed.hap"
)
DEFAULT_UNSIGNED_HAP = (
    APP_DIR / "entry" / "build" / "default" / "outputs" / "default" / "entry-default-unsigned.hap"
)
DEFAULT_LIBGAME_SO = (
    UNPACK_DIR / "apks" / "config.arm64_v8a" / "lib" / "arm64-v8a" / "libgame.so"
)
DEFAULT_ASSETS_DIR = (
    UNPACK_DIR
    / "apks"
    / "com.com2us.inotia4.normal.freefull.google.global.android.common"
    / "assets"
)
DEFAULT_RES_XML_DIR = (
    UNPACK_DIR
    / "apks"
    / "com.com2us.inotia4.normal.freefull.google.global.android.common"
    / "res"
    / "xml"
)
DEFAULT_RAWFILE_DIR = APP_DIR / "entry" / "src" / "main" / "resources" / "rawfile"

def resolve_xapk_path(
    cli_path: str | None,
    *,
    env: Mapping[str, str] | None = None,
) -> Path:
    """Resolve the XAPK input path with priority: --xapk > INOTIA4_XAPK."""
    environ = os.environ if env is None else env
    raw = cli_path or environ.get("INOTIA4_XAPK")
    if not raw:
        raise FileNotFoundError(
            "XAPK path not provided. Pass --xapk <path> or set the INOTIA4_XAPK environment variable."
        )
    path = Path(raw).expanduser().resolve()
    if not path.is_file():
        raise FileNotFoundError(f"XAPK not found: {path}")
    return path


def find_deveco_root(env: Mapping[str, str] | None = None) -> Path | None:
    """Find the local DevEco Studio installation directory from DEVECO_STUDIO_HOME."""
    environ = os.environ if env is None else env
    env_home = environ.get("DEVECO_STUDIO_HOME")
    if env_home and Path(env_home).is_dir():
        return Path(env_home)
    return None


def find_ndk_root(env: Mapping[str, str] | None = None) -> Path | None:
    """Find HarmonyOS OpenHarmony Native NDK directory from environment variables."""
    environ = os.environ if env is None else env
    env_ndk = environ.get("OHOS_NDK_HOME")
    if env_ndk and Path(env_ndk).is_dir():
        return Path(env_ndk)

    candidates: list[Path] = []
    deveco_sdk = environ.get("DEVECO_SDK_HOME")
    if deveco_sdk:
        sdk_path = Path(deveco_sdk).expanduser()
        candidates.extend(
            [
                sdk_path / "default" / "openharmony" / "native",
                sdk_path / "openharmony" / "native",
            ]
        )
    ohos_sdk = environ.get("OHOS_SDK_HOME")
    if ohos_sdk:
        ohos_path = Path(ohos_sdk).expanduser()
        candidates.extend(
            [
                ohos_path / "native",
                ohos_path / "20" / "native",
            ]
        )
    deveco = find_deveco_root(environ)
    if deveco:
        candidates.append(deveco / "sdk" / "default" / "openharmony" / "native")

    for candidate in candidates:
        if candidate.is_dir():
            return candidate
    return None


def find_llvm_tool(name: str) -> str | None:
    """Find an LLVM binutil (e.g. llvm-readelf, llvm-nm, llvm-objdump)."""
    ndk = find_ndk_root()
    if ndk:
        for suffix in (".exe", ""):
            candidate = ndk / "llvm" / "bin" / f"{name}{suffix}"
            if candidate.is_file():
                return str(candidate)
    return shutil.which(name)


def _first_existing_hdc(base_dirs: list[Path]) -> str | None:
    for base in base_dirs:
        for name in ("hdc.exe", "hdc"):
            candidate = base / name
            if candidate.is_file():
                return str(candidate)
    return None


def find_hdc(
    explicit_path: str | None = None,
    *,
    env: Mapping[str, str] | None = None,
    which_fn: Callable[[str], str | None] | None = None,
    deveco_root: Path | None = None,
) -> str | None:
    """Locate hdc.exe / hdc across CLI override, env vars, PATH, and DevEco Studio SDK."""
    if explicit_path:
        path = Path(explicit_path).expanduser().resolve()
        return str(path) if path.is_file() else None

    environ = os.environ if env is None else env
    for key in ("HDC_PATH", "INOTIA4_HDC"):
        raw = environ.get(key)
        if raw:
            candidate = Path(raw).expanduser().resolve()
            if candidate.is_file():
                return str(candidate)

    which = shutil.which if which_fn is None else which_fn
    for cmd in ("hdc", "hdc.exe"):
        found = which(cmd)
        if found:
            return found

    sdk_toolchain_dirs: list[Path] = []
    deveco_sdk = environ.get("DEVECO_SDK_HOME")
    if deveco_sdk:
        sdk_path = Path(deveco_sdk).expanduser()
        sdk_toolchain_dirs.extend(
            [
                sdk_path / "default" / "openharmony" / "toolchains",
                sdk_path / "openharmony" / "toolchains",
            ]
        )
    ohos_sdk = environ.get("OHOS_SDK_HOME")
    if ohos_sdk:
        ohos_path = Path(ohos_sdk).expanduser()
        sdk_toolchain_dirs.extend(
            [
                ohos_path / "toolchains",
                ohos_path / "20" / "toolchains",
            ]
        )

    deveco = deveco_root if deveco_root is not None else find_deveco_root(environ)
    if deveco:
        sdk_toolchain_dirs.append(deveco / "sdk" / "default" / "openharmony" / "toolchains")

    return _first_existing_hdc(sdk_toolchain_dirs)


def resolve_hdc_path(
    explicit_path: str | None = None,
    *,
    env: Mapping[str, str] | None = None,
    which_fn: Callable[[str], str | None] | None = None,
    deveco_root: Path | None = None,
) -> str:
    """Resolve hdc executable path or raise a helpful FileNotFoundError."""
    if explicit_path:
        path = Path(explicit_path).expanduser().resolve()
        if not path.is_file():
            raise FileNotFoundError(f"hdc executable not found at --hdc path: {path}")
        return str(path)

    found = find_hdc(env=env, which_fn=which_fn, deveco_root=deveco_root)
    if not found:
        raise FileNotFoundError(
            "hdc executable not found. Add hdc to PATH, set HDC_PATH / INOTIA4_HDC / "
            "DEVECO_SDK_HOME / OHOS_SDK_HOME / DEVECO_STUDIO_HOME, or pass --hdc."
        )
    return found


def resolve_hap_path(cli_path: str | None = None, *, prefer_signed: bool = True) -> Path:
    """Resolve HAP path from CLI override or default build outputs."""
    if cli_path:
        path = Path(cli_path).expanduser().resolve()
        if not path.is_file():
            raise FileNotFoundError(f"HAP file not found: {path}")
        return path

    candidates = (
        [DEFAULT_SIGNED_HAP, DEFAULT_UNSIGNED_HAP]
        if prefer_signed
        else [DEFAULT_UNSIGNED_HAP, DEFAULT_SIGNED_HAP]
    )
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    raise FileNotFoundError(
        "No built HAP found under app/entry/build/default/outputs/default/. "
        "Build with hvigorw or pass --hap <path>."
    )


def ensure_dirs() -> None:
    UNPACK_DIR.mkdir(parents=True, exist_ok=True)
    REPORT_DIR.mkdir(parents=True, exist_ok=True)
    DOCS_DIR.mkdir(parents=True, exist_ok=True)
