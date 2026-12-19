"""Tests for tools.deploy.hilog command builder, line parser, and filters."""

from __future__ import annotations

import re
import unittest

from tools.deploy import hilog


class ParseHilogLineTests(unittest.TestCase):
    def test_parses_bundle_prefixed_line(self) -> None:
        line = "12-19 14:45:58.921 30793 30793 I A00000/com.cyclameny.inotia4/Inotia4Shell: EntryAbility onBackground"
        rec = hilog.parse_hilog_line(line)
        self.assertIsNotNone(rec)
        assert rec is not None
        self.assertEqual(rec.timestamp, "12-19 14:45:58.921")
        self.assertEqual(rec.pid, 30793)
        self.assertEqual(rec.tid, 30793)
        self.assertEqual(rec.level, "I")
        self.assertEqual(rec.domain, "A00000")
        self.assertEqual(rec.bundle, "com.cyclameny.inotia4")
        self.assertEqual(rec.tag, "Inotia4Shell")
        self.assertEqual(rec.message, "EntryAbility onBackground")

    def test_parses_two_part_tag_and_year_prefix(self) -> None:
        line = "2026-12-19 14:45:59.010 1024 2048 E C03900/Inotia4NAPI: Probe failed"
        rec = hilog.parse_hilog_line(line)
        self.assertIsNotNone(rec)
        assert rec is not None
        self.assertEqual(rec.pid, 1024)
        self.assertEqual(rec.level, "E")
        self.assertIsNone(rec.bundle)
        self.assertEqual(rec.tag, "Inotia4NAPI")
        self.assertEqual(rec.message, "Probe failed")

    def test_returns_none_for_unstructured_line(self) -> None:
        self.assertIsNone(hilog.parse_hilog_line("   libgame=OK base=0x1000"))


class HilogFilterTests(unittest.TestCase):
    SAMPLE_LINES = [
        "12-19 14:45:58.921 30793 30793 D A00000/com.cyclameny.inotia4/Inotia4EGL: frame tick",
        "12-19 14:45:58.925 30793 30793 I A00000/com.cyclameny.inotia4/Inotia4Shell: XComponent onLoad",
        "12-19 14:45:59.000 30793 30793 W A00000/com.cyclameny.inotia4/Inotia4NAPI: rawfile skipped",
        "12-19 14:45:59.100 99999 99999 E C03900/com.other.app/OtherTag: unrelated error",
        "continuation line without header",
    ]

    def test_filter_by_tags_and_min_level(self) -> None:
        flt = hilog.HilogFilter(tags=("Inotia4Shell", "Inotia4NAPI"), min_level="WARN")
        matched = list(hilog.filter_hilog_lines(self.SAMPLE_LINES, flt))
        self.assertEqual(matched, [self.SAMPLE_LINES[2]])

    def test_filter_by_pid_and_regex(self) -> None:
        flt = hilog.HilogFilter(pids=(30793,), regex=re.compile(r"XComponent"))
        matched = list(hilog.filter_hilog_lines(self.SAMPLE_LINES, flt))
        self.assertEqual(matched, [self.SAMPLE_LINES[1]])

    def test_filter_by_bundle(self) -> None:
        flt = hilog.HilogFilter(bundle="com.cyclameny.inotia4")
        matched = list(hilog.filter_hilog_lines(self.SAMPLE_LINES, flt))
        self.assertEqual(matched, self.SAMPLE_LINES[:3])


class BuildHilogCmdTests(unittest.TestCase):
    def test_modes_do_not_combine_mutually_exclusive_flags(self) -> None:
        tail_cmd = hilog.build_hilog_cmd("hdc.exe", target="DEV1", mode="tail", tail_lines=50)
        self.assertEqual(tail_cmd, ["hdc.exe", "-t", "DEV1", "shell", "hilog", "-z", "50"])

        dump_cmd = hilog.build_hilog_cmd("hdc.exe", mode="dump")
        self.assertEqual(dump_cmd, ["hdc.exe", "shell", "hilog", "-x"])

        clear_cmd = hilog.build_hilog_cmd("hdc.exe", mode="clear")
        self.assertEqual(clear_cmd, ["hdc.exe", "shell", "hilog", "-r"])

        follow_cmd = hilog.build_hilog_cmd(
            "hdc.exe",
            mode="follow",
            tags=("A", "B"),
            pids=(101, 202),
            min_level="W",
            regex="Probe",
        )
        self.assertEqual(
            follow_cmd,
            [
                "hdc.exe",
                "shell",
                "hilog",
                "-T",
                "A,B",
                "-P",
                "101,202",
                "-L",
                "W,E,F",
                "-e",
                "Probe",
            ],
        )

    def test_truncates_tags_and_pids_to_hilog_limits(self) -> None:
        tags = [f"T{i}" for i in range(12)]
        pids = list(range(1, 8))
        cmd = hilog.build_hilog_cmd("hdc.exe", mode="tail", tags=tags, pids=pids)
        self.assertIn(",".join(tags[:10]), cmd)
        self.assertIn("1,2,3,4,5", cmd)

    def test_parse_tag_args(self) -> None:
        self.assertEqual(
            hilog.parse_tag_args(["Inotia4Shell,Inotia4NAPI", "Inotia4Shell"], use_default_tags=True),
            ("Inotia4Shell", "Inotia4NAPI"),
        )
        self.assertEqual(hilog.parse_tag_args(None, use_default_tags=False), ())
        self.assertEqual(hilog.parse_tag_args(None, use_default_tags=True), hilog.DEFAULT_HILOG_TAGS)


if __name__ == "__main__":
    unittest.main()
