"""Unpack Inotia 4 XAPK into the gitignored .work/unpacked directory.

Usage:
    python tools/analyze/unpack_xapk.py [--xapk <path>] [--out <dir>] [--clean] [--skip-verify]
"""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import sys
import zipfile
from pathlib import Path
from typing import Any

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent))

from tools.common import REPORT_DIR, UNPACK_DIR, resolve_xapk_path

EXPECTED_PACKAGE_NAME = "com.com2us.inotia4.normal.freefull.google.global.android.common"
EXPECTED_VERSION_NAME = "1.4.2"
EXPECTED_VERSION_CODE = "142001"
EXPECTED_XAPK_SHA256 = "762BDA409674A28553B441DADC3C8C742E32DFF998D0157BF9C67B81E7E15DC7"


def compute_sha256(path: Path, *, chunk_size: int = 1024 * 1024) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as fh:
        while True:
            chunk = fh.read(chunk_size)
            if not chunk:
                break
            digest.update(chunk)
    return digest.hexdigest().upper()


def verify_xapk_sha256(path: Path, expected_sha256: str = EXPECTED_XAPK_SHA256) -> str:
    actual = compute_sha256(path)
    expected = expected_sha256.upper()
    if actual != expected:
        raise ValueError(
            f"XAPK SHA-256 mismatch for {path.name}: expected {expected}, got {actual}. "
            "Download the fixed Inotia 4 v1.4.2 archive listed in README.md, "
            "or pass --skip-verify to bypass."
        )
    return actual


def verify_manifest(manifest: dict[str, Any]) -> None:
    checks = (
        ("package_name", EXPECTED_PACKAGE_NAME),
        ("version_name", EXPECTED_VERSION_NAME),
        ("version_code", EXPECTED_VERSION_CODE),
    )
    mismatches = [
        f"{key}: expected {expected!r}, got {manifest.get(key)!r}"
        for key, expected in checks
        if str(manifest.get(key, "")) != expected
    ]
    if mismatches:
        raise ValueError(
            "XAPK manifest mismatch (" + "; ".join(mismatches) + "). "
            "Pass --skip-verify to bypass."
        )


def extract_zip(zip_path: Path, dest: Path) -> list[str]:
    dest.mkdir(parents=True, exist_ok=True)
    names: list[str] = []
    with zipfile.ZipFile(zip_path, "r") as zf:
        for info in zf.infolist():
            names.append(info.filename)
            if info.is_dir():
                continue
            target = (dest / info.filename).resolve()
            if not str(target).startswith(str(dest.resolve())):
                raise ValueError(f"Unsafe zip entry path: {info.filename}")
            target.parent.mkdir(parents=True, exist_ok=True)
            with zf.open(info, "r") as src, open(target, "wb") as dst:
                shutil.copyfileobj(src, dst)
    return names


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Unpack XAPK and nested APKs.")
    parser.add_argument("--xapk", help="Path to Inotia 4 .xapk (or set INOTIA4_XAPK).")
    parser.add_argument("--out", default=str(UNPACK_DIR), help="Output directory (default: .work/unpacked).")
    parser.add_argument("--clean", action="store_true", help="Remove output directory before unpacking.")
    parser.add_argument(
        "--skip-verify",
        action="store_true",
        help="Skip SHA-256 and manifest.json version checks.",
    )
    args = parser.parse_args(argv)

    xapk_path = resolve_xapk_path(args.xapk)
    xapk_sha256 = compute_sha256(xapk_path) if args.skip_verify else verify_xapk_sha256(xapk_path)
    if args.skip_verify:
        print(f"[unpack] Skipping SHA-256 verification (--skip-verify); actual={xapk_sha256}")
    else:
        print(f"[unpack] Verified XAPK SHA-256: {xapk_sha256}")

    out_dir = Path(args.out).resolve()
    if args.clean and out_dir.exists():
        shutil.rmtree(out_dir)

    xapk_root = out_dir / "xapk"
    print(f"[unpack] Extracting XAPK: {xapk_path} -> {xapk_root}")
    xapk_entries = extract_zip(xapk_path, xapk_root)

    manifest: dict[str, Any] = {}
    manifest_file = xapk_root / "manifest.json"
    if manifest_file.is_file():
        manifest = json.loads(manifest_file.read_text(encoding="utf-8", errors="replace"))
    if not args.skip_verify:
        verify_manifest(manifest)

    apk_summaries = []
    apks_out = out_dir / "apks"
    for apk_path in sorted(xapk_root.glob("*.apk")):
        apk_name = apk_path.stem
        apk_dest = apks_out / apk_name
        print(f"[unpack] Extracting APK: {apk_path.name} -> {apk_dest}")
        entries = extract_zip(apk_path, apk_dest)
        so_files = [e for e in entries if e.startswith("lib/") and e.endswith(".so")]
        dex_files = [e for e in entries if e.endswith(".dex")]
        asset_files = [e for e in entries if e.startswith("assets/")]
        apk_summaries.append(
            {
                "apk": apk_path.name,
                "size_bytes": apk_path.stat().st_size,
                "entry_count": len(entries),
                "so_files": so_files,
                "dex_files": dex_files,
                "asset_count": len(asset_files),
            }
        )

    obb_files = [e for e in xapk_entries if e.lower().endswith(".obb")]
    summary = {
        "xapk_file": xapk_path.name,
        "xapk_size_bytes": xapk_path.stat().st_size,
        "xapk_sha256": xapk_sha256,
        "xapk_entries": xapk_entries,
        "manifest": manifest,
        "apks": apk_summaries,
        "obb_files": obb_files,
    }

    REPORT_DIR.mkdir(parents=True, exist_ok=True)
    report_path = REPORT_DIR / "xapk_summary.json"
    report_path.write_text(json.dumps(summary, indent=2, ensure_ascii=False), encoding="utf-8")
    print(f"[unpack] Summary saved to {report_path}")
    for apk in apk_summaries:
        print(
            f"  - {apk['apk']}: {apk['size_bytes'] / 1048576:.2f} MB, "
            f"{len(apk['dex_files'])} dex, {len(apk['so_files'])} so, {apk['asset_count']} assets"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
