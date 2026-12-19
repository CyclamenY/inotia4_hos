"""Cross-platform Python build wrapper for Inotia 4 HarmonyOS HAP.

Auto-discovers `ohpm` and `hvigorw` from CLI flags, PATH, DEVECO_STUDIO_HOME, or
DEVECO_SDK_HOME (no vendored wrapper binaries or hardcoded paths required).

Usage:
    python tools/build/build_hap.py --mode release
    python tools/build/build_hap.py --xapk <path> --mode release
    python -m tools.build --mode debug --dry-run
"""

from __future__ import annotations

import argparse
import os
import shlex
import shutil
import subprocess
import sys
from collections.abc import Callable, Mapping, Sequence
from pathlib import Path

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent))

from tools.common import (
    APP_DIR,
    DEFAULT_SIGNED_HAP,
    DEFAULT_UNSIGNED_HAP,
    REPO_ROOT,
    find_deveco_root,
)


def _candidate_deveco_roots(
    *,
    env: Mapping[str, str],
    deveco_home: str | None = None,
) -> list[Path]:
    roots: list[Path] = []
    if deveco_home:
        candidate = Path(deveco_home).expanduser()
        if candidate.is_dir():
            roots.append(candidate)
    env_home = find_deveco_root(env)
    if env_home and env_home not in roots:
        roots.append(env_home)
    deveco_sdk = env.get("DEVECO_SDK_HOME")
    if deveco_sdk:
        parent = Path(deveco_sdk).expanduser().resolve().parent
        if parent.is_dir() and parent not in roots:
            roots.append(parent)
    return roots


def resolve_deveco_tool(
    name: str,
    *,
    rel_bin_dir: tuple[str, ...],
    explicit_path: str | None = None,
    env: Mapping[str, str] | None = None,
    deveco_home: str | None = None,
    which_fn: Callable[[str], str | None] | None = None,
) -> str:
    """Locate a DevEco CLI tool (`hvigorw` or `ohpm`) without hardcoded paths."""
    if explicit_path:
        path = Path(explicit_path).expanduser().resolve()
        if not path.is_file():
            raise FileNotFoundError(f"{name} executable not found at explicit path: {path}")
        return str(path)

    environ = os.environ if env is None else env
    which = shutil.which if which_fn is None else which_fn
    for cmd_name in (name, f"{name}.bat", f"{name}.cmd"):
        found = which(cmd_name)
        if found:
            return found

    for root in _candidate_deveco_roots(env=environ, deveco_home=deveco_home):
        base = root.joinpath(*rel_bin_dir)
        for cmd_name in (f"{name}.bat", f"{name}.cmd", name):
            candidate = base / cmd_name
            if candidate.is_file():
                return str(candidate)

    raise FileNotFoundError(
        f"{name} executable not found. Add {name} to PATH, set DEVECO_STUDIO_HOME / "
        f"DEVECO_SDK_HOME, or pass --deveco-home / --{name}."
    )


def build_process_env(
    env: Mapping[str, str] | None = None,
    *,
    deveco_home: str | None = None,
) -> dict[str, str]:
    """Build subprocess environment with DEVECO_SDK_HOME derived when possible."""
    merged = dict(os.environ if env is None else env)
    if not merged.get("DEVECO_SDK_HOME"):
        for root in _candidate_deveco_roots(env=merged, deveco_home=deveco_home):
            sdk_dir = root / "sdk"
            if sdk_dir.is_dir():
                merged["DEVECO_SDK_HOME"] = str(sdk_dir)
                break
    return merged


def build_ohpm_command(ohpm_path: str) -> list[str]:
    return [ohpm_path, "install"]


def build_hap_command(
    hvigorw_path: str,
    *,
    mode: str = "debug",
    product: str = "default",
    daemon: bool = False,
) -> list[str]:
    cmd = [
        hvigorw_path,
        "assembleHap",
        "--mode",
        "module",
        "-p",
        f"product={product}",
        "-p",
        f"buildMode={mode}",
    ]
    if not daemon:
        cmd.append("--no-daemon")
    return cmd


def _run_step(
    cmd: Sequence[str],
    *,
    cwd: Path,
    env: Mapping[str, str],
    dry_run: bool,
) -> None:
    rendered = " ".join(shlex.quote(str(part)) for part in cmd)
    print(f"[build] ({cwd}) {rendered}")
    if dry_run:
        return
    result = subprocess.run(list(cmd), cwd=str(cwd), env=dict(env), check=False)
    if result.returncode != 0:
        raise RuntimeError(f"Command failed (rc={result.returncode}): {rendered}")


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="build_hap",
        description="Build Inotia 4 HarmonyOS HAP (optionally unpack XAPK and stage rawfile first).",
    )
    parser.add_argument(
        "--mode",
        choices=("debug", "release"),
        default="debug",
        help="Build mode (default: debug). Release automatically hides the debug HUD.",
    )
    parser.add_argument("--product", default="default", help="Hvigor product name (default: default).")
    parser.add_argument(
        "--deveco-home",
        help="Path to DevEco Studio installation root (overrides DEVECO_STUDIO_HOME).",
    )
    parser.add_argument("--hvigorw", help="Explicit path to hvigorw / hvigorw.bat.")
    parser.add_argument("--ohpm", help="Explicit path to ohpm / ohpm.bat.")
    parser.add_argument(
        "--xapk",
        help="Optional XAPK path: runs unpack_xapk.py --clean and stage_rawfile.py --clean before building.",
    )
    parser.add_argument(
        "--skip-verify",
        action="store_true",
        help="Pass --skip-verify to unpack_xapk.py (only used with --xapk).",
    )
    parser.add_argument("--skip-ohpm", action="store_true", help="Skip `ohpm install`.")
    parser.add_argument("--daemon", action="store_true", help="Allow hvigorw daemon (omit --no-daemon).")
    parser.add_argument("--dry-run", action="store_true", help="Print commands without executing.")
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = _build_parser()
    args = parser.parse_args(list(argv) if argv is not None else None)

    env = build_process_env(deveco_home=args.deveco_home)
    if not env.get("DEVECO_SDK_HOME") and not args.dry_run:
        print(
            "[build] Warning: DEVECO_SDK_HOME is not set; hvigorw may fail unless configured.",
            file=sys.stderr,
        )

    hvigorw_path = resolve_deveco_tool(
        "hvigorw",
        rel_bin_dir=("tools", "hvigor", "bin"),
        explicit_path=args.hvigorw,
        env=env,
        deveco_home=args.deveco_home,
    )
    ohpm_path: str | None = None
    if not args.skip_ohpm:
        ohpm_path = resolve_deveco_tool(
            "ohpm",
            rel_bin_dir=("tools", "ohpm", "bin"),
            explicit_path=args.ohpm,
            env=env,
            deveco_home=args.deveco_home,
        )

    if args.xapk:
        unpack_cmd = [
            sys.executable,
            str(REPO_ROOT / "tools" / "analyze" / "unpack_xapk.py"),
            "--xapk",
            args.xapk,
            "--clean",
        ]
        if args.skip_verify:
            unpack_cmd.append("--skip-verify")
        _run_step(unpack_cmd, cwd=REPO_ROOT, env=env, dry_run=args.dry_run)

        stage_cmd = [
            sys.executable,
            str(REPO_ROOT / "tools" / "assets" / "stage_rawfile.py"),
            "--clean",
        ]
        _run_step(stage_cmd, cwd=REPO_ROOT, env=env, dry_run=args.dry_run)

    if ohpm_path:
        _run_step(build_ohpm_command(ohpm_path), cwd=APP_DIR, env=env, dry_run=args.dry_run)

    _run_step(
        build_hap_command(
            hvigorw_path,
            mode=args.mode,
            product=args.product,
            daemon=args.daemon,
        ),
        cwd=APP_DIR,
        env=env,
        dry_run=args.dry_run,
    )

    if not args.dry_run:
        print("[build] Build outputs:")
        for hap in (DEFAULT_UNSIGNED_HAP, DEFAULT_SIGNED_HAP):
            if hap.is_file():
                size_mb = hap.stat().st_size / (1024 * 1024)
                print(f"  - {hap.relative_to(REPO_ROOT)} ({hap.stat().st_size} B, {size_mb:.1f} MB)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
