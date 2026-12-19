"""Inspect extracted game assets directory layout, file counts, sizes, and magic headers."""

from __future__ import annotations

import argparse
import json
import sys
from collections import Counter, defaultdict
from pathlib import Path

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent))

from tools.common import REPORT_DIR, UNPACK_DIR


def classify_magic(header: bytes) -> str:
    if header.startswith(b"\x89PNG\r\n\x1a\n"):
        return "PNG"
    if header.startswith(b"\xff\xd8\xff"):
        return "JPEG"
    if header.startswith(b"OggS"):
        return "OGG"
    if header.startswith(b"RIFF") and header[8:12] == b"WAVE":
        return "WAV"
    if header.startswith(b"ID3") or header[:2] in (b"\xff\xfb", b"\xff\xf3", b"\xff\xf2"):
        return "MP3"
    if header.startswith(b"PK\x03\x04"):
        return "ZIP"
    if header.startswith(b"\x1f\x8b"):
        return "GZIP"
    if len(header) >= 2 and header[0] == 0x78 and header[1] in (0x01, 0x5E, 0x9C, 0xDA):
        return "ZLIB"
    if header.startswith(b"SQLite format 3"):
        return "SQLITE"
    if header.startswith(b"<?xml") or header.startswith(b"\xef\xbb\xbf<?xml"):
        return "XML"
    if header.startswith(b"BM"):
        return "BMP"
    if header.startswith(b"GIF8"):
        return "GIF"
    if header.startswith(b"PVR\x03") or (len(header) >= 48 and header[44:48] == b"PVR!"):
        return "PVR"
    if header.startswith(b"PKM "):
        return "ETC1_PKM"
    if header.startswith(b"KTX "):
        return "KTX"
    if header.startswith(b"UnityFS"):
        return "UnityFS"
    if header.startswith(b"\x00\x01\x00\x00") or header.startswith(b"OTTO"):
        return "FONT_TTF_OTF"
    if all(b in (9, 10, 13) or 32 <= b <= 126 for b in header[:16]) and len(header) >= 4:
        return "ASCII_TEXT"
    return "UNKNOWN_BINARY"


def main() -> int:
    parser = argparse.ArgumentParser(description="Analyze extracted assets/ directories.")
    parser.add_argument("--unpacked", default=str(UNPACK_DIR), help="Unpacked directory root.")
    args = parser.parse_args()

    unpacked = Path(args.unpacked).resolve()
    asset_roots = sorted(p for p in unpacked.rglob("assets") if p.is_dir())
    if not asset_roots:
        raise FileNotFoundError(f"No assets/ directory found under {unpacked}")

    roots_report = []
    for assets_dir in asset_roots:
        rel_root = assets_dir.relative_to(unpacked).as_posix()
        ext_counts: Counter[str] = Counter()
        ext_sizes: defaultdict[str, int] = defaultdict(int)
        dir_counts: Counter[str] = Counter()
        dir_sizes: defaultdict[str, int] = defaultdict(int)
        magic_by_ext: defaultdict[str, Counter[str]] = defaultdict(Counter)
        samples_by_ext: defaultdict[str, list[dict]] = defaultdict(list)

        total_files = 0
        total_bytes = 0
        lang_candidates: list[str] = []

        for f in sorted(assets_dir.rglob("*")):
            if not f.is_file():
                continue
            total_files += 1
            sz = f.stat().st_size
            total_bytes += sz
            rel = f.relative_to(assets_dir).as_posix()
            ext = f.suffix.lower() or "(no_ext)"
            top_dir = rel.split("/", 1)[0] if "/" in rel else "(root)"
            ext_counts[ext] += 1
            ext_sizes[ext] += sz
            dir_counts[top_dir] += 1
            dir_sizes[top_dir] += sz

            if any(tok in rel.lower() for tok in ("lang", "locale", "kor", "eng", "jpn", "chn", "cht", "chs", "string", "text", "msg", "font", ".ttf", ".otf")):
                if len(lang_candidates) < 120:
                    lang_candidates.append(rel)

            with open(f, "rb") as fp:
                hdr = fp.read(32)
            magic = classify_magic(hdr)
            magic_by_ext[ext][magic] += 1
            if len(samples_by_ext[ext]) < 6:
                ascii_preview = "".join(chr(b) if 32 <= b < 127 else "." for b in hdr[:24])
                samples_by_ext[ext].append(
                    {
                        "path": rel,
                        "size": sz,
                        "magic": magic,
                        "hex": hdr[:24].hex(" "),
                        "ascii": ascii_preview,
                    }
                )

        roots_report.append(
            {
                "assets_root": rel_root,
                "total_files": total_files,
                "total_bytes": total_bytes,
                "top_dirs": [
                    {"dir": d, "files": dir_counts[d], "bytes": dir_sizes[d]}
                    for d in sorted(dir_counts, key=lambda k: (-dir_sizes[k], k))
                ],
                "extensions": [
                    {
                        "ext": e,
                        "files": ext_counts[e],
                        "bytes": ext_sizes[e],
                        "magic_counts": dict(magic_by_ext[e].most_common()),
                        "samples": samples_by_ext[e],
                    }
                    for e in sorted(ext_counts, key=lambda k: (-ext_sizes[k], k))
                ],
                "language_or_font_candidates": lang_candidates,
            }
        )
        print(f"[assets] {rel_root}: {total_files} files, {total_bytes / 1048576:.2f} MB")
        for row in roots_report[-1]["extensions"][:12]:
            print(f"         {row['ext']:10s}  files={row['files']:4d}  size={row['bytes']/1048576:6.2f} MB  magic={row['magic_counts']}")

    REPORT_DIR.mkdir(parents=True, exist_ok=True)
    out_path = REPORT_DIR / "assets_report.json"
    out_path.write_text(json.dumps({"asset_roots": roots_report}, indent=2, ensure_ascii=False), encoding="utf-8")
    print(f"[assets] Report saved to {out_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
