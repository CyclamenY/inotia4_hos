"""Tests for SHA-256 and manifest verification in tools.analyze.unpack_xapk."""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

from tools.analyze import unpack_xapk


class VerifyXapkTests(unittest.TestCase):
    def test_verify_sha256_accepts_matching_digest(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            sample = Path(tmp) / "sample.xapk"
            sample.write_bytes(b"inotia4-test")
            expected = unpack_xapk.compute_sha256(sample)
            self.assertEqual(unpack_xapk.verify_xapk_sha256(sample, expected.lower()), expected)

    def test_verify_sha256_rejects_mismatch(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            sample = Path(tmp) / "wrong.xapk"
            sample.write_bytes(b"wrong-content")
            with self.assertRaises(ValueError) as ctx:
                unpack_xapk.verify_xapk_sha256(sample, "0" * 64)
            self.assertIn("--skip-verify", str(ctx.exception))

    def test_verify_manifest_accepts_expected_values(self) -> None:
        unpack_xapk.verify_manifest(
            {
                "package_name": unpack_xapk.EXPECTED_PACKAGE_NAME,
                "version_name": unpack_xapk.EXPECTED_VERSION_NAME,
                "version_code": unpack_xapk.EXPECTED_VERSION_CODE,
            }
        )

    def test_verify_manifest_rejects_wrong_version(self) -> None:
        with self.assertRaises(ValueError) as ctx:
            unpack_xapk.verify_manifest(
                {
                    "package_name": unpack_xapk.EXPECTED_PACKAGE_NAME,
                    "version_name": "1.4.1",
                    "version_code": "141000",
                }
            )
        self.assertIn("version_name", str(ctx.exception))
        self.assertIn("version_code", str(ctx.exception))


if __name__ == "__main__":
    unittest.main()
