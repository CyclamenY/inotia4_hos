"""HarmonyOS hilog command builder, record parser, and stream/snapshot filter."""

from __future__ import annotations

import argparse
import re
import shlex
import subprocess
import sys
from collections.abc import Iterable, Iterator, Sequence
from dataclasses import dataclass
from pathlib import Path
from re import Pattern

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent))

from tools.common import DEFAULT_BUNDLE_NAME, resolve_hdc_path
from tools.deploy.hdc import HdcClient, build_shell_cmd

DEFAULT_HILOG_TAGS: tuple[str, ...] = (
    "Inotia4Shell",
    "Inotia4NAPI",
    "Inotia4EGL",
    "Inotia4Runtime",
    "Inotia4Loader",
    "Inotia4Bionic",
    "Inotia4GlesShim",
    "Inotia4JNI",
    "Inotia4Audio",
)

LEVEL_ORDER: dict[str, int] = {
    "D": 1,
    "I": 2,
    "W": 3,
    "E": 4,
    "F": 5,
}

_LEVEL_ALIASES: dict[str, str] = {
    "D": "D",
    "DEBUG": "D",
    "I": "I",
    "INFO": "I",
    "W": "W",
    "WARN": "W",
    "WARNING": "W",
    "E": "E",
    "ERROR": "E",
    "F": "F",
    "FATAL": "F",
}

# Examples:
# 12-19 14:45:58.921 30793 30793 I A00000/com.cyclameny.inotia4/Inotia4Shell: msg
# 2026-12-19 14:45:58.921 30793 30793 I C03900/Ace: msg
_HILOG_LINE_RE = re.compile(
    r"^(?P<ts>(?:\d{4}-)?\d{2}-\d{2}\s+\d{2}:\d{2}:\d{2}\.\d+)\s+"
    r"(?P<pid>\d+)\s+(?P<tid>\d+)\s+"
    r"(?P<level>[DIWEF])\s+"
    r"(?P<domain>[0-9A-Za-z_]+)/"
    r"(?:(?P<bundle>[^/:]+)/(?P<tag_with_bundle>[^:]+)|(?P<tag_only>[^:]+)):\s*"
    r"(?P<msg>.*)$"
)


def normalize_log_level(level: str | None) -> str | None:
    """Normalize short or long log level name to one of D/I/W/E/F."""
    if level is None:
        return None
    key = level.strip().upper()
    if not key:
        return None
    if key not in _LEVEL_ALIASES:
        raise ValueError(f"Unsupported hilog level: {level!r}")
    return _LEVEL_ALIASES[key]


@dataclass(frozen=True)
class HilogRecord:
    timestamp: str
    pid: int
    tid: int
    level: str
    domain: str
    bundle: str | None
    tag: str
    message: str
    raw: str


def parse_hilog_line(line: str) -> HilogRecord | None:
    """Parse a single HarmonyOS hilog text line into a HilogRecord."""
    stripped = line.rstrip("\r\n")
    match = _HILOG_LINE_RE.match(stripped)
    if not match:
        return None
    tag = match.group("tag_with_bundle") or match.group("tag_only") or ""
    return HilogRecord(
        timestamp=match.group("ts"),
        pid=int(match.group("pid")),
        tid=int(match.group("tid")),
        level=match.group("level"),
        domain=match.group("domain"),
        bundle=match.group("bundle"),
        tag=tag.strip(),
        message=match.group("msg"),
        raw=stripped,
    )


@dataclass
class HilogFilter:
    """Client-side hilog line filter supporting tags, PIDs, bundle, level, and regex."""

    tags: tuple[str, ...] = ()
    pids: tuple[int, ...] = ()
    bundle: str | None = None
    min_level: str | None = None
    regex: Pattern[str] | None = None

    def __post_init__(self) -> None:
        self.min_level = normalize_log_level(self.min_level)

    def matches(self, line: str) -> bool:
        raw = line.rstrip("\r\n")
        if not raw:
            return False

        record = parse_hilog_line(raw)
        if record is None:
            if self.tags or self.pids or self.bundle or self.min_level:
                return False
            return self.regex.search(raw) is not None if self.regex else True

        if self.pids and record.pid not in self.pids:
            return False
        if self.tags and record.tag not in self.tags:
            return False
        if self.bundle:
            if record.bundle is not None:
                if record.bundle != self.bundle:
                    return False
            elif self.bundle not in raw:
                return False
        if self.min_level and LEVEL_ORDER[record.level] < LEVEL_ORDER[self.min_level]:
            return False
        if self.regex and self.regex.search(raw) is None:
            return False
        return True


def filter_hilog_lines(lines: Iterable[str], log_filter: HilogFilter) -> Iterator[str]:
    """Yield lines from `lines` matching `log_filter`, stripping trailing CR/LF."""
    for line in lines:
        cleaned = line.rstrip("\r\n")
        if log_filter.matches(cleaned):
            yield cleaned


def build_hilog_cmd(
    hdc_path: str,
    *,
    target: str | None = None,
    mode: str = "tail",
    tail_lines: int = 100,
    head_lines: int | None = None,
    tags: Sequence[str] = (),
    pids: Sequence[int] = (),
    min_level: str | None = None,
    regex: str | None = None,
    log_types: Sequence[str] = (),
) -> list[str]:
    """Build `hdc shell hilog ...` command avoiding mutually exclusive query flags."""
    hilog_args: list[str] = ["hilog"]

    if mode == "clear":
        hilog_args.append("-r")
        if log_types:
            hilog_args.extend(["-t", ",".join(log_types)])
        return build_shell_cmd(hdc_path, hilog_args, target=target)

    if mode == "dump":
        hilog_args.append("-x")
    elif mode == "tail":
        hilog_args.extend(["-z", str(tail_lines)])
    elif mode == "head":
        count = head_lines if head_lines is not None else tail_lines
        hilog_args.extend(["-a", str(count)])
    elif mode != "follow":
        raise ValueError(f"Unsupported hilog mode: {mode!r}")

    if log_types:
        hilog_args.extend(["-t", ",".join(log_types)])
    if tags:
        # HarmonyOS hilog accepts at most 10 tags in -T.
        hilog_args.extend(["-T", ",".join(tags[:10])])
    if pids:
        # HarmonyOS hilog accepts at most 5 PIDs in -P.
        hilog_args.extend(["-P", ",".join(str(pid) for pid in pids[:5])])
    normalized_level = normalize_log_level(min_level)
    if normalized_level:
        levels = [lvl for lvl, order in LEVEL_ORDER.items() if order >= LEVEL_ORDER[normalized_level]]
        hilog_args.extend(["-L", ",".join(levels)])
    if regex:
        hilog_args.extend(["-e", regex])

    return build_shell_cmd(hdc_path, hilog_args, target=target)


def parse_tag_args(raw_tags: Sequence[str] | None, *, use_default_tags: bool) -> tuple[str, ...]:
    """Expand comma-separated / repeated --tag flags into an ordered unique tuple."""
    if not raw_tags:
        return DEFAULT_HILOG_TAGS if use_default_tags else ()
    seen: list[str] = []
    for item in raw_tags:
        for part in item.split(","):
            tag = part.strip()
            if tag and tag not in seen:
                seen.append(tag)
    return tuple(seen)


def capture_hilog(
    client: HdcClient,
    *,
    target: str | None = None,
    mode: str = "tail",
    tail_lines: int = 100,
    tags: Sequence[str] = (),
    pids: Sequence[int] = (),
    bundle: str | None = None,
    min_level: str | None = None,
    regex: str | None = None,
    clear_first: bool = False,
) -> int:
    """Clear/capture/stream hilog and print matched lines to stdout."""
    if clear_first:
        client.run(build_hilog_cmd(client.hdc_path, target=target, mode="clear"))

    cmd = build_hilog_cmd(
        client.hdc_path,
        target=target,
        mode=mode,
        tail_lines=tail_lines,
        tags=tags,
        pids=pids,
        min_level=min_level,
        regex=regex,
    )
    compiled_regex = re.compile(regex) if regex else None
    log_filter = HilogFilter(
        tags=tuple(tags),
        pids=tuple(pids),
        bundle=bundle,
        min_level=min_level,
        regex=compiled_regex,
    )

    if client.dry_run:
        print("[dry-run]", " ".join(shlex.quote(part) for part in cmd))
        return 0

    if mode != "follow":
        output = client.run(cmd)
        matched = 0
        for line in filter_hilog_lines(output.splitlines(), log_filter):
            print(line)
            matched += 1
        if matched == 0:
            print("[hilog] No matching log lines.")
        return 0

    proc = subprocess.Popen(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
        bufsize=1,
    )
    try:
        assert proc.stdout is not None
        for line in filter_hilog_lines(proc.stdout, log_filter):
            print(line, flush=True)
    except KeyboardInterrupt:
        proc.terminate()
        proc.wait(timeout=5)
        return 0
    return proc.wait()


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="Filter and capture HarmonyOS hilog via hdc.")
    parser.add_argument("--hdc", help="Explicit path to hdc.exe.")
    parser.add_argument("-t", "--target", help="Target device ID from `hdc list targets`.")
    parser.add_argument("--bundle", default=DEFAULT_BUNDLE_NAME, help="App bundle name.")
    parser.add_argument(
        "--tag",
        action="append",
        help="Hilog tag filter (repeatable or comma-separated). Defaults to Inotia4 tags.",
    )
    parser.add_argument(
        "--all-tags",
        action="store_true",
        help="Disable default Inotia4 tag list and match all tags.",
    )
    parser.add_argument("--pid", type=int, action="append", default=[], help="Filter by PID.")
    parser.add_argument(
        "--auto-pid",
        action="store_true",
        help="Resolve current PID via `pidof <bundle>` before reading hilog.",
    )
    parser.add_argument("--level", help="Minimum log level (D/I/W/E/F).")
    parser.add_argument("--regex", help="Regular expression filter.")
    parser.add_argument("--tail", type=int, default=100, help="Tail N lines (default: 100).")
    parser.add_argument("--dump", action="store_true", help="Dump entire buffer (`hilog -x`).")
    parser.add_argument("--follow", action="store_true", help="Stream logs continuously.")
    parser.add_argument("--clear", action="store_true", help="Clear hilog buffer before querying.")
    parser.add_argument("--dry-run", action="store_true", help="Print commands without running.")
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)

    hdc_path = resolve_hdc_path(args.hdc)
    client = HdcClient(hdc_path, dry_run=args.dry_run)
    target = client.resolve_target(args.target)

    pids = list(args.pid)
    if args.auto_pid and not args.dry_run:
        pids.extend(client.query_pids(args.bundle, target=target))
    unique_pids = tuple(dict.fromkeys(pids))

    tags = parse_tag_args(args.tag, use_default_tags=not args.all_tags)
    mode = "follow" if args.follow else ("dump" if args.dump else "tail")
    bundle_filter = args.bundle if (args.all_tags and not unique_pids) else None

    return capture_hilog(
        client,
        target=target,
        mode=mode,
        tail_lines=args.tail,
        tags=tags,
        pids=unique_pids,
        bundle=bundle_filter,
        min_level=args.level,
        regex=args.regex,
        clear_first=args.clear,
    )


if __name__ == "__main__":
    raise SystemExit(main())
