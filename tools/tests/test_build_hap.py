"""Tests for tools.build.build_hap tool discovery and command builders."""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

from tools.build import build_hap


class BuildHapTests(unittest.TestCase):
    def test_explicit_tool_path_wins(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "hvigorw.bat"
            exe.write_text("stub", encoding="utf-8")
            found = build_hap.resolve_deveco_tool(
                "hvigorw",
                rel_bin_dir=("tools", "hvigor", "bin"),
                explicit_path=str(exe),
                env={},
                which_fn=lambda _: None,
            )
            self.assertEqual(found, str(exe.resolve()))

    def test_discovers_tool_under_deveco_studio_home(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tool = Path(tmp) / "tools" / "hvigor" / "bin" / "hvigorw.bat"
            tool.parent.mkdir(parents=True)
            tool.write_text("stub", encoding="utf-8")
            found = build_hap.resolve_deveco_tool(
                "hvigorw",
                rel_bin_dir=("tools", "hvigor", "bin"),
                env={"DEVECO_STUDIO_HOME": tmp},
                which_fn=lambda _: None,
            )
            self.assertEqual(found, str(tool))

    def test_discovers_tool_from_deveco_sdk_home_parent(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            sdk = Path(tmp) / "sdk"
            sdk.mkdir()
            tool = Path(tmp) / "tools" / "ohpm" / "bin" / "ohpm.bat"
            tool.parent.mkdir(parents=True)
            tool.write_text("stub", encoding="utf-8")
            found = build_hap.resolve_deveco_tool(
                "ohpm",
                rel_bin_dir=("tools", "ohpm", "bin"),
                env={"DEVECO_SDK_HOME": str(sdk)},
                which_fn=lambda _: None,
            )
            self.assertEqual(found, str(tool))

    def test_missing_tool_raises_helpful_error(self) -> None:
        with self.assertRaises(FileNotFoundError) as ctx:
            build_hap.resolve_deveco_tool(
                "hvigorw",
                rel_bin_dir=("tools", "hvigor", "bin"),
                env={},
                which_fn=lambda _: None,
            )
        self.assertIn("DEVECO_STUDIO_HOME", str(ctx.exception))

    def test_build_process_env_derives_deveco_sdk_home(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            sdk = Path(tmp) / "sdk"
            sdk.mkdir()
            env = build_hap.build_process_env({"DEVECO_STUDIO_HOME": tmp})
            self.assertEqual(env["DEVECO_SDK_HOME"], str(sdk))

    def test_build_hap_command_flags(self) -> None:
        cmd = build_hap.build_hap_command("hvigorw.bat", mode="release", product="default")
        self.assertEqual(
            cmd,
            [
                "hvigorw.bat",
                "assembleHap",
                "--mode",
                "module",
                "-p",
                "product=default",
                "-p",
                "buildMode=release",
                "--no-daemon",
            ],
        )
        cmd_daemon = build_hap.build_hap_command("hvigorw", mode="debug", daemon=True)
        self.assertNotIn("--no-daemon", cmd_daemon)


if __name__ == "__main__":
    unittest.main()
