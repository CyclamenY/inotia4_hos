"""Pure-Python DEX analyzer to extract native methods, JNI bridge classes, and SDK layout.

Does not require androguard or external packages.
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
from collections import Counter
from pathlib import Path

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent))

from tools.common import REPORT_DIR, UNPACK_DIR

ACC_NATIVE = 0x0100
ACC_STATIC = 0x0008
ACC_PUBLIC = 0x0001


def read_uleb128(data: bytes, pos: int) -> tuple[int, int]:
    result = 0
    shift = 0
    while True:
        b = data[pos]
        pos += 1
        result |= (b & 0x7F) << shift
        if (b & 0x80) == 0:
            break
        shift += 7
    return result, pos


def decode_mutf8(raw: bytes) -> str:
    return raw.decode("utf-8", errors="replace")


class DexFile:
    def __init__(self, path: Path) -> None:
        self.path = path
        self.data = path.read_bytes()
        if not self.data.startswith(b"dex\n"):
            raise ValueError(f"Not a valid DEX file: {path}")

        (
            self.magic,
            self.checksum,
            self.signature,
            self.file_size,
            self.header_size,
            self.endian_tag,
            self.link_size,
            self.link_off,
            self.map_off,
            self.string_ids_size,
            self.string_ids_off,
            self.type_ids_size,
            self.type_ids_off,
            self.proto_ids_size,
            self.proto_ids_off,
            self.field_ids_size,
            self.field_ids_off,
            self.method_ids_size,
            self.method_ids_off,
            self.class_defs_size,
            self.class_defs_off,
            self.data_size,
            self.data_off,
        ) = struct.unpack_from("<8sI20s20I", self.data, 0)

        self.strings = self._read_strings()
        self.types = self._read_types()
        self.protos = self._read_protos()
        self.methods = self._read_methods()

    def _read_strings(self) -> list[str]:
        out: list[str] = []
        for i in range(self.string_ids_size):
            str_data_off = struct.unpack_from("<I", self.data, self.string_ids_off + i * 4)[0]
            _, pos = read_uleb128(self.data, str_data_off)
            end = self.data.index(0, pos)
            out.append(decode_mutf8(self.data[pos:end]))
        return out

    def _read_types(self) -> list[str]:
        out: list[str] = []
        for i in range(self.type_ids_size):
            desc_idx = struct.unpack_from("<I", self.data, self.type_ids_off + i * 4)[0]
            out.append(self.strings[desc_idx])
        return out

    def _read_protos(self) -> list[str]:
        out: list[str] = []
        for i in range(self.proto_ids_size):
            _, ret_idx, params_off = struct.unpack_from("<III", self.data, self.proto_ids_off + i * 12)
            params: list[str] = []
            if params_off != 0:
                size = struct.unpack_from("<I", self.data, params_off)[0]
                for j in range(size):
                    t_idx = struct.unpack_from("<H", self.data, params_off + 4 + j * 2)[0]
                    params.append(self.types[t_idx])
            out.append(f"({''.join(params)}){self.types[ret_idx]}")
        return out

    def _read_methods(self) -> list[tuple[str, str, str]]:
        out: list[tuple[str, str, str]] = []
        for i in range(self.method_ids_size):
            class_idx, proto_idx, name_idx = struct.unpack_from("<HHI", self.data, self.method_ids_off + i * 8)
            out.append((self.types[class_idx], self.strings[name_idx], self.protos[proto_idx]))
        return out

    def _expected_jni_name(self, class_desc: str, method_name: str) -> str:
        cls = class_desc[1:-1] if class_desc.startswith("L") and class_desc.endswith(";") else class_desc
        # Basic JNI name mangling
        def mangle(s: str) -> str:
            return (
                s.replace("_", "_1")
                .replace(";", "_2")
                .replace("[", "_3")
                .replace("/", "_")
                .replace("$", "_00024")
            )
        return f"Java_{mangle(cls)}_{mangle(method_name)}"

    def analyze(self) -> dict:
        pkg_counter: Counter[str] = Counter()
        app_classes: list[dict] = []
        native_methods: list[dict] = []

        for i in range(self.class_defs_size):
            (
                class_idx,
                access_flags,
                superclass_idx,
                interfaces_off,
                source_file_idx,
                annotations_off,
                class_data_off,
                static_values_off,
            ) = struct.unpack_from("<8I", self.data, self.class_defs_off + i * 32)
            class_desc = self.types[class_idx]
            cls_name = class_desc[1:-1] if class_desc.startswith("L") and class_desc.endswith(";") else class_desc
            parts = cls_name.split("/")
            pkg = "/".join(parts[: min(3, len(parts) - 1)]) or "(default)"
            pkg_counter[pkg] += 1

            super_desc = self.types[superclass_idx] if superclass_idx != 0xFFFFFFFF else ""
            cls_methods: list[dict] = []
            cls_native_methods: list[dict] = []

            if class_data_off != 0:
                pos = class_data_off
                static_fields_size, pos = read_uleb128(self.data, pos)
                instance_fields_size, pos = read_uleb128(self.data, pos)
                direct_methods_size, pos = read_uleb128(self.data, pos)
                virtual_methods_size, pos = read_uleb128(self.data, pos)

                for _ in range(static_fields_size + instance_fields_size):
                    _, pos = read_uleb128(self.data, pos)
                    _, pos = read_uleb128(self.data, pos)

                for group_name, count in (("direct", direct_methods_size), ("virtual", virtual_methods_size)):
                    method_idx = 0
                    for _ in range(count):
                        diff, pos = read_uleb128(self.data, pos)
                        method_idx += diff
                        m_flags, pos = read_uleb128(self.data, pos)
                        _, pos = read_uleb128(self.data, pos)  # code_off
                        if method_idx < len(self.methods):
                            _, m_name, m_sig = self.methods[method_idx]
                        else:
                            m_name, m_sig = f"unknown_{method_idx}", ""
                        is_native = bool(m_flags & ACC_NATIVE)
                        is_static = bool(m_flags & ACC_STATIC)
                        m_info = {
                            "name": m_name,
                            "sig": m_sig,
                            "static": is_static,
                            "native": is_native,
                            "kind": group_name,
                        }
                        if is_native:
                            nm = {
                                "class": cls_name,
                                "method": m_name,
                                "sig": m_sig,
                                "static": is_static,
                                "expected_jni_symbol": self._expected_jni_name(class_desc, m_name),
                            }
                            native_methods.append(nm)
                            cls_native_methods.append(nm)
                        if cls_name.startswith("com/com2us/inotia4") or "Wrapper" in cls_name or cls_native_methods:
                            cls_methods.append(m_info)

            if cls_name.startswith("com/com2us/inotia4") or cls_native_methods or (
                cls_name.startswith("com/com2us/") and any(k in cls_name.lower() for k in ("wrapper", "renderer", "gl", "sound", "audio", "game", "jni", "native"))
            ):
                app_classes.append(
                    {
                        "class": cls_name,
                        "super": super_desc[1:-1] if super_desc.startswith("L") and super_desc.endswith(";") else super_desc,
                        "native_count": len(cls_native_methods),
                        "method_count": len(cls_methods),
                        "methods": cls_methods if (cls_name.startswith("com/com2us/inotia4") or cls_native_methods) else [],
                    }
                )

        # Look for loadLibrary calls and audio/GL/asset/SDK strings
        load_lib_hints = [s for s in self.strings if s in ("game", "inotia4", "c2s", "fmod", "openal", "ogg", "vorbis") or "loadLibrary" in s]
        com2us_pkgs = {k: v for k, v in pkg_counter.most_common() if k.startswith("com/com2us")}
        top_pkgs = pkg_counter.most_common(40)

        return {
            "version": self.magic.decode("ascii", errors="ignore").strip("\x00\n"),
            "file_size": self.file_size,
            "string_count": self.string_ids_size,
            "class_count": self.class_defs_size,
            "method_count": self.method_ids_size,
            "native_method_count": len(native_methods),
            "native_methods": native_methods,
            "com2us_packages": com2us_pkgs,
            "top_packages": [{"pkg": p, "classes": c} for p, c in top_pkgs],
            "app_and_bridge_classes": app_classes,
            "load_library_hints": sorted(set(load_lib_hints)),
        }


def main() -> int:
    parser = argparse.ArgumentParser(description="Analyze DEX files extracted from XAPK.")
    parser.add_argument("--unpacked", default=str(UNPACK_DIR), help="Unpacked directory root.")
    args = parser.parse_args()

    unpacked = Path(args.unpacked).resolve()
    dex_files = sorted(unpacked.rglob("*.dex"))
    if not dex_files:
        raise FileNotFoundError(f"No .dex files found under {unpacked}")

    dex_reports = []
    all_native = []
    for dex_path in dex_files:
        rel = dex_path.relative_to(unpacked).as_posix()
        print(f"[dex] Parsing {rel} ({dex_path.stat().st_size / 1048576:.2f} MB)...")
        dex = DexFile(dex_path)
        rep = dex.analyze()
        rep["rel_path"] = rel
        dex_reports.append(rep)
        all_native.extend(rep["native_methods"])
        print(f"      classes={rep['class_count']}, methods={rep['method_count']}, native_methods={rep['native_method_count']}")

    REPORT_DIR.mkdir(parents=True, exist_ok=True)
    out_path = REPORT_DIR / "dex_report.json"
    out_path.write_text(
        json.dumps(
            {
                "dex_count": len(dex_reports),
                "total_native_methods": len(all_native),
                "dex_files": dex_reports,
            },
            indent=2,
            ensure_ascii=False,
        ),
        encoding="utf-8",
    )
    print(f"[dex] Report saved to {out_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
