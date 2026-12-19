"""Stage unpacked Inotia 4 binaries/assets/xml into HarmonyOS rawfile/ with a manifest JSON."""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import sys
from collections.abc import Iterable, Sequence
from dataclasses import dataclass
from pathlib import Path
from typing import Any

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent))

from tools.common import (
    DEFAULT_ASSETS_DIR,
    DEFAULT_LIBGAME_SO,
    DEFAULT_RAWFILE_DIR,
    DEFAULT_RES_XML_DIR,
    REPO_ROOT,
)

MANIFEST_FILENAME = "inotia4_bundle_manifest.json"
MANIFEST_SCHEMA_VERSION = 1
DEFAULT_GAME_VERSION = "1.4.2"
MANAGED_TOP_LEVEL_ITEMS = ("libgame.so", "assets", "res", MANIFEST_FILENAME)


@dataclass(frozen=True)
class SourceMapping:
    """Maps a local source file to its POSIX relative path under rawfile/."""

    src: Path
    rel_path: str


def _validate_relative_posix_path(rel_path: str) -> str:
    if not rel_path or "\x00" in rel_path or "\\" in rel_path:
        raise ValueError(f"Invalid relative bundle path: {rel_path!r}")
    if rel_path.startswith("/") or rel_path.endswith("/"):
        raise ValueError(f"Bundle path must be relative without leading/trailing slash: {rel_path!r}")
    parts = rel_path.split("/")
    for part in parts:
        if not part or part in (".", "..") or ":" in part:
            raise ValueError(f"Unsafe bundle path segment in {rel_path!r}")
    return rel_path


def _sha256_file(path: Path, *, chunk_size: int = 1024 * 1024) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as fh:
        while True:
            chunk = fh.read(chunk_size)
            if not chunk:
                break
            digest.update(chunk)
    return digest.hexdigest()


def collect_source_files(
    *,
    libgame_path: Path,
    assets_dir: Path,
    res_xml_dir: Path,
) -> list[SourceMapping]:
    """Collect libgame.so, assets/, and res/xml/ mapped to rawfile/ relative paths."""
    if not libgame_path.is_file():
        raise FileNotFoundError(f"libgame.so not found: {libgame_path}")
    if not assets_dir.is_dir():
        raise FileNotFoundError(f"assets directory not found: {assets_dir}")
    if not res_xml_dir.is_dir():
        raise FileNotFoundError(f"res/xml directory not found: {res_xml_dir}")

    mappings: list[SourceMapping] = [SourceMapping(src=libgame_path, rel_path="libgame.so")]
    seen: set[str] = {"libgame.so"}

    for base_dir, prefix in ((assets_dir, "assets"), (res_xml_dir, "res/xml")):
        files = sorted(p for p in base_dir.rglob("*") if p.is_file())
        for src in files:
            rel = f"{prefix}/{src.relative_to(base_dir).as_posix()}"
            _validate_relative_posix_path(rel)
            if rel in seen:
                raise ValueError(f"Duplicate bundle path detected: {rel}")
            seen.add(rel)
            mappings.append(SourceMapping(src=src, rel_path=rel))

    mappings.sort(key=lambda item: item.rel_path)
    return mappings


def compute_fingerprint(entries: Iterable[dict[str, Any]]) -> str:
    """Compute a deterministic SHA-256 fingerprint over sorted manifest file entries."""
    sorted_entries = sorted(entries, key=lambda e: str(e["path"]))
    digest = hashlib.sha256()
    for entry in sorted_entries:
        line = f"{entry['path']}\0{entry['size']}\0{entry.get('sha256', '')}\n"
        digest.update(line.encode("utf-8"))
    return digest.hexdigest()


def build_manifest(
    mappings: Sequence[SourceMapping],
    *,
    game_version: str = DEFAULT_GAME_VERSION,
) -> dict[str, Any]:
    """Build deterministic bundle manifest dict from source mappings."""
    entries: list[dict[str, Any]] = []
    total_bytes = 0
    seen: set[str] = set()

    for mapping in sorted(mappings, key=lambda item: item.rel_path):
        rel = _validate_relative_posix_path(mapping.rel_path)
        if rel in seen:
            raise ValueError(f"Duplicate bundle path in manifest: {rel}")
        seen.add(rel)
        size = mapping.src.stat().st_size
        sha256 = _sha256_file(mapping.src)
        total_bytes += size
        entries.append({"path": rel, "size": size, "sha256": sha256})

    return {
        "schemaVersion": MANIFEST_SCHEMA_VERSION,
        "gameVersion": game_version,
        "fingerprint": compute_fingerprint(entries),
        "totalFiles": len(entries),
        "totalBytes": total_bytes,
        "files": entries,
    }


def _assert_safe_out_dir(out_dir: Path) -> Path:
    resolved = out_dir.expanduser().resolve()
    if resolved == resolved.parent:
        raise ValueError(f"Refusing to operate on filesystem root: {resolved}")
    if resolved == REPO_ROOT.resolve():
        raise ValueError(f"Refusing to operate on repository root: {resolved}")
    if resolved.exists() and not resolved.is_dir():
        raise ValueError(f"Output path exists and is not a directory: {resolved}")
    return resolved


def clean_rawfile_dir(out_dir: Path, *, dry_run: bool = False) -> list[Path]:
    """Remove only managed staged items inside out_dir (never touches unrelated files)."""
    resolved = _assert_safe_out_dir(out_dir)
    if not resolved.exists():
        return []

    removed: list[Path] = []
    for name in MANAGED_TOP_LEVEL_ITEMS:
        target = resolved / name
        if not target.exists() and not target.is_symlink():
            continue
        removed.append(target)
        if dry_run:
            continue
        if target.is_symlink() or target.is_file():
            target.unlink()
        elif target.is_dir():
            shutil.rmtree(target)
    return removed


def stage_rawfile(
    *,
    libgame_path: Path = DEFAULT_LIBGAME_SO,
    assets_dir: Path = DEFAULT_ASSETS_DIR,
    res_xml_dir: Path = DEFAULT_RES_XML_DIR,
    out_dir: Path = DEFAULT_RAWFILE_DIR,
    game_version: str = DEFAULT_GAME_VERSION,
    clean: bool = False,
    dry_run: bool = False,
) -> dict[str, Any]:
    """Stage libgame.so, assets/, res/xml/ and manifest JSON into out_dir."""
    resolved_out = _assert_safe_out_dir(out_dir)
    mappings = collect_source_files(
        libgame_path=libgame_path.expanduser().resolve(),
        assets_dir=assets_dir.expanduser().resolve(),
        res_xml_dir=res_xml_dir.expanduser().resolve(),
    )
    manifest = build_manifest(mappings, game_version=game_version)

    if clean:
        clean_rawfile_dir(resolved_out, dry_run=dry_run)

    if not dry_run:
        resolved_out.mkdir(parents=True, exist_ok=True)
        for mapping in mappings:
            dest = resolved_out / mapping.rel_path
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(mapping.src, dest)
        manifest_path = resolved_out / MANIFEST_FILENAME
        manifest_path.write_text(
            json.dumps(manifest, indent=2, ensure_ascii=False) + "\n",
            encoding="utf-8",
        )

    return manifest


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="stage_rawfile",
        description=(
            "Stage unpacked Inotia 4 libgame.so, assets/, and res/xml/ into "
            "HarmonyOS resources/rawfile/ with a deterministic manifest JSON."
        ),
    )
    parser.add_argument(
        "--libgame",
        type=Path,
        default=DEFAULT_LIBGAME_SO,
        help="Path to unpacked ARM64 libgame.so.",
    )
    parser.add_argument(
        "--assets",
        type=Path,
        default=DEFAULT_ASSETS_DIR,
        help="Path to unpacked assets directory.",
    )
    parser.add_argument(
        "--xml",
        type=Path,
        default=DEFAULT_RES_XML_DIR,
        help="Path to unpacked res/xml directory.",
    )
    parser.add_argument(
        "--out",
        type=Path,
        default=DEFAULT_RAWFILE_DIR,
        help="Output rawfile directory (default: app/entry/src/main/resources/rawfile).",
    )
    parser.add_argument(
        "--game-version",
        default=DEFAULT_GAME_VERSION,
        help=f"Game version string recorded in manifest (default: {DEFAULT_GAME_VERSION}).",
    )
    parser.add_argument(
        "--clean",
        action="store_true",
        help="Remove previously staged managed items in --out before staging.",
    )
    parser.add_argument(
        "--clean-only",
        action="store_true",
        help="Remove managed staged items in --out and exit (return to empty-shell dev state).",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Compute manifest and print actions without writing or deleting files.",
    )
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)

    if args.clean_only:
        removed = clean_rawfile_dir(args.out, dry_run=args.dry_run)
        action = "Would remove" if args.dry_run else "Removed"
        if not removed:
            print(f"[stage_rawfile] Nothing to clean in {args.out}")
        else:
            for item in removed:
                print(f"[stage_rawfile] {action}: {item}")
        return 0

    manifest = stage_rawfile(
        libgame_path=args.libgame,
        assets_dir=args.assets,
        res_xml_dir=args.xml,
        out_dir=args.out,
        game_version=args.game_version,
        clean=args.clean,
        dry_run=args.dry_run,
    )
    total_mb = manifest["totalBytes"] / (1024 * 1024)
    prefix = "Would stage" if args.dry_run else "Staged"
    print(
        f"[stage_rawfile] {prefix} {manifest['totalFiles']} files ({total_mb:.2f} MiB) "
        f"-> {args.out}"
    )
    print(
        f"[stage_rawfile] Manifest: {args.out / MANIFEST_FILENAME} "
        f"(schema={manifest['schemaVersion']}, version={manifest['gameVersion']}, "
        f"fingerprint={manifest['fingerprint'][:16]}...)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
