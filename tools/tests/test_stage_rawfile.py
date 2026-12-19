"""Unit tests for tools.assets.stage_rawfile."""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from tools.assets import stage_rawfile as sr
from tools.common import paths


def _create_fixture_sources(root: Path) -> tuple[Path, Path, Path]:
    libgame = root / "src" / "libgame.so"
    libgame.parent.mkdir(parents=True, exist_ok=True)
    libgame.write_bytes(b"\x7fELF" + b"libgame-payload")

    assets_dir = root / "src" / "assets"
    (assets_dir / "common" / "game_res" / "SOUND" / "BGM").mkdir(parents=True, exist_ok=True)
    (assets_dir / "common" / "game_res" / "title.jpg").write_bytes(b"PNGDATA")
    (assets_dir / "common" / "game_res" / "SOUND" / "BGM" / "bgm01.ogg").write_bytes(b"OggS01")

    xml_dir = root / "src" / "res" / "xml"
    xml_dir.mkdir(parents=True, exist_ok=True)
    (xml_dir / "config.xml").write_text("<config><lang>zh</lang></config>", encoding="utf-8")

    return libgame, assets_dir, xml_dir


class StageRawfileTests(unittest.TestCase):
    def test_stage_layout_and_manifest_determinism(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            libgame, assets_dir, xml_dir = _create_fixture_sources(root)
            out_a = root / "out_a" / "rawfile"
            out_b = root / "out_b" / "rawfile"

            manifest_a = sr.stage_rawfile(
                libgame_path=libgame,
                assets_dir=assets_dir,
                res_xml_dir=xml_dir,
                out_dir=out_a,
                game_version="1.4.2",
            )
            manifest_b = sr.stage_rawfile(
                libgame_path=libgame,
                assets_dir=assets_dir,
                res_xml_dir=xml_dir,
                out_dir=out_b,
                game_version="1.4.2",
            )

            self.assertEqual(manifest_a, manifest_b)
            self.assertEqual(manifest_a["schemaVersion"], 1)
            self.assertEqual(manifest_a["gameVersion"], "1.4.2")
            self.assertEqual(manifest_a["totalFiles"], 4)

            rel_paths = [entry["path"] for entry in manifest_a["files"]]
            self.assertEqual(
                rel_paths,
                [
                    "assets/common/game_res/SOUND/BGM/bgm01.ogg",
                    "assets/common/game_res/title.jpg",
                    "libgame.so",
                    "res/xml/config.xml",
                ],
            )

            for rel in rel_paths:
                self.assertTrue((out_a / rel).is_file(), f"Missing staged file: {rel}")

            written_text_a = (out_a / sr.MANIFEST_FILENAME).read_text(encoding="utf-8")
            written_text_b = (out_b / sr.MANIFEST_FILENAME).read_text(encoding="utf-8")
            self.assertEqual(written_text_a, written_text_b)
            self.assertEqual(json.loads(written_text_a), manifest_a)

    def test_fingerprint_changes_when_content_changes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            libgame, assets_dir, xml_dir = _create_fixture_sources(root)
            out_dir = root / "rawfile"

            m1 = sr.stage_rawfile(
                libgame_path=libgame,
                assets_dir=assets_dir,
                res_xml_dir=xml_dir,
                out_dir=out_dir,
            )
            (xml_dir / "config.xml").write_text("<config><lang>en</lang></config>", encoding="utf-8")
            m2 = sr.stage_rawfile(
                libgame_path=libgame,
                assets_dir=assets_dir,
                res_xml_dir=xml_dir,
                out_dir=out_dir,
                clean=True,
            )
            self.assertNotEqual(m1["fingerprint"], m2["fingerprint"])

    def test_clean_only_removes_managed_items_and_preserves_unrelated(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            libgame, assets_dir, xml_dir = _create_fixture_sources(root)
            out_dir = root / "rawfile"

            sr.stage_rawfile(
                libgame_path=libgame,
                assets_dir=assets_dir,
                res_xml_dir=xml_dir,
                out_dir=out_dir,
            )
            keep_file = out_dir / "custom_keep.txt"
            keep_file.write_text("keep", encoding="utf-8")

            removed = sr.clean_rawfile_dir(out_dir)
            removed_names = {p.name for p in removed}
            self.assertEqual(removed_names, set(sr.MANAGED_TOP_LEVEL_ITEMS))
            self.assertTrue(keep_file.is_file())
            self.assertFalse((out_dir / "libgame.so").exists())
            self.assertFalse((out_dir / "assets").exists())
            self.assertFalse((out_dir / "res").exists())
            self.assertFalse((out_dir / sr.MANIFEST_FILENAME).exists())

    def test_clean_refuses_repo_root_and_file_path(self) -> None:
        with self.assertRaises(ValueError):
            sr.clean_rawfile_dir(paths.REPO_ROOT)

        with tempfile.TemporaryDirectory() as tmp:
            file_path = Path(tmp) / "not_a_dir.txt"
            file_path.write_text("x", encoding="utf-8")
            with self.assertRaises(ValueError):
                sr.clean_rawfile_dir(file_path)

    def test_missing_source_raises_file_not_found(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            libgame, assets_dir, xml_dir = _create_fixture_sources(root)
            with self.assertRaises(FileNotFoundError):
                sr.collect_source_files(
                    libgame_path=root / "missing.so",
                    assets_dir=assets_dir,
                    res_xml_dir=xml_dir,
                )
            with self.assertRaises(FileNotFoundError):
                sr.collect_source_files(
                    libgame_path=libgame,
                    assets_dir=root / "missing_assets",
                    res_xml_dir=xml_dir,
                )
            with self.assertRaises(FileNotFoundError):
                sr.collect_source_files(
                    libgame_path=libgame,
                    assets_dir=assets_dir,
                    res_xml_dir=root / "missing_xml",
                )

    def test_dry_run_writes_nothing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            libgame, assets_dir, xml_dir = _create_fixture_sources(root)
            out_dir = root / "rawfile_dry"

            manifest = sr.stage_rawfile(
                libgame_path=libgame,
                assets_dir=assets_dir,
                res_xml_dir=xml_dir,
                out_dir=out_dir,
                dry_run=True,
            )
            self.assertEqual(manifest["totalFiles"], 4)
            self.assertFalse(out_dir.exists())

    def test_direct_and_module_cli_invocation(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            libgame, assets_dir, xml_dir = _create_fixture_sources(root)
            out_direct = root / "direct" / "rawfile"
            out_module = root / "module" / "rawfile"
            script_path = paths.REPO_ROOT / "tools" / "assets" / "stage_rawfile.py"

            res_direct = subprocess.run(
                [
                    sys.executable,
                    str(script_path),
                    "--libgame",
                    str(libgame),
                    "--assets",
                    str(assets_dir),
                    "--xml",
                    str(xml_dir),
                    "--out",
                    str(out_direct),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(res_direct.returncode, 0, res_direct.stderr)
            self.assertTrue((out_direct / sr.MANIFEST_FILENAME).is_file())

            res_module = subprocess.run(
                [
                    sys.executable,
                    "-m",
                    "tools.assets.stage_rawfile",
                    "--libgame",
                    str(libgame),
                    "--assets",
                    str(assets_dir),
                    "--xml",
                    str(xml_dir),
                    "--out",
                    str(out_module),
                    "--clean",
                ],
                cwd=str(paths.REPO_ROOT),
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(res_module.returncode, 0, res_module.stderr)
            self.assertEqual(
                (out_direct / sr.MANIFEST_FILENAME).read_text(encoding="utf-8"),
                (out_module / sr.MANIFEST_FILENAME).read_text(encoding="utf-8"),
            )

            res_clean = subprocess.run(
                [
                    sys.executable,
                    "-m",
                    "tools.assets",
                    "--out",
                    str(out_module),
                    "--clean-only",
                ],
                cwd=str(paths.REPO_ROOT),
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(res_clean.returncode, 0, res_clean.stderr)
            self.assertFalse((out_module / "libgame.so").exists())

    def test_validate_relative_path_rejects_traversal(self) -> None:
        for bad in ("", "/abs", "a/../b", "a\\b", "C:/win", "dir/", "a//b", "a/./b"):
            with self.assertRaises(ValueError, msg=f"Should reject {bad!r}"):
                sr._validate_relative_posix_path(bad)


if __name__ == "__main__":
    unittest.main()
