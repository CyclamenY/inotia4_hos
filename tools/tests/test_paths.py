"""Tests for tools.common.paths (hdc/hap discovery and fallback logic)."""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from tools.common import paths


class FindHdcTests(unittest.TestCase):
    def test_explicit_path_wins(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            hdc_file = Path(tmp) / "custom_hdc.exe"
            hdc_file.write_text("stub", encoding="utf-8")
            found = paths.find_hdc(
                str(hdc_file),
                env={},
                which_fn=lambda _: r"C:\path\hdc.exe",
            )
            self.assertEqual(found, str(hdc_file.resolve()))

    def test_missing_explicit_path_raises_in_resolve(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            missing = Path(tmp) / "no_such_hdc.exe"
            self.assertIsNone(paths.find_hdc(str(missing), env={}))
            with self.assertRaises(FileNotFoundError):
                paths.resolve_hdc_path(str(missing), env={})

    def test_env_override_takes_priority_over_path(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            env_hdc = Path(tmp) / "env_hdc.exe"
            env_hdc.write_text("stub", encoding="utf-8")
            found = paths.find_hdc(
                env={"HDC_PATH": str(env_hdc)},
                which_fn=lambda _: r"C:\path\hdc.exe",
            )
            self.assertEqual(found, str(env_hdc.resolve()))

    def test_which_used_before_deveco_fallback(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            deveco = Path(tmp) / "DevEcoStudio"
            sdk_hdc = deveco / "sdk" / "default" / "openharmony" / "toolchains" / "hdc.exe"
            sdk_hdc.parent.mkdir(parents=True)
            sdk_hdc.write_text("stub", encoding="utf-8")

            found = paths.find_hdc(
                env={},
                which_fn=lambda name: r"C:\tools\hdc.exe" if name == "hdc" else None,
                deveco_root=deveco,
            )
            self.assertEqual(found, r"C:\tools\hdc.exe")

    def test_falls_back_to_deveco_sdk_when_not_on_path(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            deveco = Path(tmp) / "DevEcoStudio"
            sdk_hdc = deveco / "sdk" / "default" / "openharmony" / "toolchains" / "hdc.exe"
            sdk_hdc.parent.mkdir(parents=True)
            sdk_hdc.write_text("stub", encoding="utf-8")

            found = paths.find_hdc(
                env={},
                which_fn=lambda _: None,
                deveco_root=deveco,
            )
            self.assertEqual(found, str(sdk_hdc))

    def test_falls_back_to_deveco_sdk_home_env(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            sdk_root = Path(tmp) / "sdk"
            sdk_hdc = sdk_root / "default" / "openharmony" / "toolchains" / "hdc.exe"
            sdk_hdc.parent.mkdir(parents=True)
            sdk_hdc.write_text("stub", encoding="utf-8")

            found = paths.find_hdc(
                env={"DEVECO_SDK_HOME": str(sdk_root)},
                which_fn=lambda _: None,
                deveco_root=Path(tmp) / "nonexistent",
            )
            self.assertEqual(found, str(sdk_hdc))

    def test_resolve_raises_when_unavailable(self) -> None:
        with self.assertRaises(FileNotFoundError) as ctx:
            paths.resolve_hdc_path(env={}, which_fn=lambda _: None)
        self.assertIn("hdc executable not found", str(ctx.exception))


class ResolveXapkPathTests(unittest.TestCase):
    def test_missing_cli_and_env_raises(self) -> None:
        with self.assertRaises(FileNotFoundError) as ctx:
            paths.resolve_xapk_path(None, env={})
        self.assertIn("INOTIA4_XAPK", str(ctx.exception))

    def test_env_var_used_when_cli_absent(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            xapk = Path(tmp) / "game.xapk"
            xapk.write_bytes(b"pk")
            self.assertEqual(paths.resolve_xapk_path(None, env={"INOTIA4_XAPK": str(xapk)}), xapk.resolve())

    def test_cli_overrides_env_var(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            env_xapk = Path(tmp) / "env.xapk"
            cli_xapk = Path(tmp) / "cli.xapk"
            env_xapk.write_bytes(b"1")
            cli_xapk.write_bytes(b"2")
            resolved = paths.resolve_xapk_path(str(cli_xapk), env={"INOTIA4_XAPK": str(env_xapk)})
            self.assertEqual(resolved, cli_xapk.resolve())


class FindSdkDirsTests(unittest.TestCase):
    def test_find_deveco_root_requires_env(self) -> None:
        self.assertIsNone(paths.find_deveco_root(env={}))
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(paths.find_deveco_root(env={"DEVECO_STUDIO_HOME": tmp}), Path(tmp))

    def test_find_ndk_root_from_deveco_sdk_home(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            ndk = Path(tmp) / "default" / "openharmony" / "native"
            ndk.mkdir(parents=True)
            self.assertEqual(paths.find_ndk_root(env={"DEVECO_SDK_HOME": tmp}), ndk)

    def test_find_ndk_root_returns_none_without_env(self) -> None:
        self.assertIsNone(paths.find_ndk_root(env={}))


class ResolveHapPathTests(unittest.TestCase):
    def test_prefers_signed_hap_by_default(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            signed = Path(tmp) / "signed.hap"
            unsigned = Path(tmp) / "unsigned.hap"
            signed.write_text("s", encoding="utf-8")
            unsigned.write_text("u", encoding="utf-8")

            with (
                patch.object(paths, "DEFAULT_SIGNED_HAP", signed),
                patch.object(paths, "DEFAULT_UNSIGNED_HAP", unsigned),
            ):
                self.assertEqual(paths.resolve_hap_path(), signed)
                self.assertEqual(paths.resolve_hap_path(prefer_signed=False), unsigned)

    def test_falls_back_to_unsigned_if_signed_missing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            signed = Path(tmp) / "signed.hap"
            unsigned = Path(tmp) / "unsigned.hap"
            unsigned.write_text("u", encoding="utf-8")

            with (
                patch.object(paths, "DEFAULT_SIGNED_HAP", signed),
                patch.object(paths, "DEFAULT_UNSIGNED_HAP", unsigned),
            ):
                self.assertEqual(paths.resolve_hap_path(), unsigned)

    def test_explicit_missing_hap_raises(self) -> None:
        with self.assertRaises(FileNotFoundError):
            paths.resolve_hap_path("nonexistent_app.hap")


if __name__ == "__main__":
    unittest.main()
