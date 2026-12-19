"""CLI for deploying Inotia 4 HAP, pushing .work/ binaries/assets, and reading hilog."""

from __future__ import annotations

import argparse
import json
import sys
import time
from collections.abc import Sequence
from pathlib import Path

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent))

from tools.common import (
    DEFAULT_ABILITY_NAME,
    DEFAULT_ASSETS_DIR,
    DEFAULT_BUNDLE_NAME,
    DEFAULT_LIBGAME_SO,
    DEFAULT_RES_XML_DIR,
    resolve_hap_path,
    resolve_hdc_path,
)
from tools.deploy.hdc import (
    SANDBOX_FILES_REL,
    HdcClient,
    HdcCommandError,
    build_file_send_cmd,
    build_force_stop_cmd,
    build_install_cmd,
    build_mkdir_sandbox_cmd,
    build_sandbox_remote_path,
    build_start_ability_cmd,
    build_uninstall_cmd,
)
from tools.deploy.hilog import (
    build_hilog_cmd,
    capture_hilog,
    parse_tag_args,
)


def _push_to_sandbox(
    client: HdcClient,
    *,
    local_path: Path,
    bundle_name: str,
    remote_rel: str,
    target: str | None,
    ability_name: str | None = DEFAULT_ABILITY_NAME,
    compress: bool = False,
) -> str:
    if not local_path.exists():
        raise FileNotFoundError(f"Source path not found: {local_path}")

    remote_dest = build_sandbox_remote_path(remote_rel)
    if local_path.is_dir():
        ensure_dir = remote_dest
    else:
        ensure_dir = remote_dest.rsplit("/", 1)[0] if "/" in remote_dest else SANDBOX_FILES_REL

    mkdir_cmd = build_mkdir_sandbox_cmd(client.hdc_path, bundle_name, ensure_dir, target=target)
    try:
        client.run(mkdir_cmd, check_hdc_fail_marker=True)
    except HdcCommandError as exc:
        if "Invalid bundle name" not in exc.output or not ability_name or client.dry_run:
            raise
        # HarmonyOS mounts /mnt/debug/<user>/debug_hap/<bundle> on first ability launch.
        client.run(
            build_start_ability_cmd(client.hdc_path, bundle_name, ability_name, target=target),
            check_hdc_fail_marker=True,
        )
        time.sleep(1.0)
        client.run(build_force_stop_cmd(client.hdc_path, bundle_name, target=target), check=False)
        client.run(mkdir_cmd, check_hdc_fail_marker=True)

    output = client.run(
        build_file_send_cmd(
            client.hdc_path,
            local_path,
            remote_dest,
            target=target,
            bundle_name=bundle_name,
            compress=compress,
        ),
        check_hdc_fail_marker=True,
    )
    return output


def _add_common_device_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--hdc", help="Explicit path to hdc.exe.")
    parser.add_argument("-t", "--target", help="Target device ID from `hdc list targets`.")
    parser.add_argument("--dry-run", action="store_true", help="Print commands without running.")


def _add_hilog_filter_args(parser: argparse.ArgumentParser) -> None:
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
        help="Resolve current PID via `pidof <bundle>` before querying hilog.",
    )
    parser.add_argument("--level", help="Minimum log level (D/I/W/E/F).")
    parser.add_argument("--regex", help="Regular expression filter.")
    parser.add_argument("--tail", type=int, default=100, help="Tail N lines (default: 100).")
    parser.add_argument("--dump", action="store_true", help="Dump entire buffer (`hilog -x`).")
    parser.add_argument("--follow", action="store_true", help="Stream logs continuously.")
    parser.add_argument("--clear", action="store_true", help="Clear hilog buffer before reading.")


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="deploy_app",
        description="Deploy, push sandbox files, launch, and capture hilog for Inotia 4 HarmonyOS.",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p_devices = sub.add_parser("devices", help="List connected HarmonyOS devices / emulators.")
    _add_common_device_args(p_devices)

    p_info = sub.add_parser("info", help="Query target uname -m, cpu.abilist, and API version.")
    _add_common_device_args(p_info)
    p_info.add_argument("--json", action="store_true", help="Output JSON.")

    p_install = sub.add_parser("install", help="Install HAP onto target device.")
    _add_common_device_args(p_install)
    p_install.add_argument("--hap", help="Path to .hap (defaults to signed HAP if present).")
    p_install.add_argument("--no-replace", action="store_true", help="Omit -r replace flag.")
    p_install.add_argument("--grant", action="store_true", help="Pass -g to grant permissions.")

    p_uninstall = sub.add_parser("uninstall", help="Uninstall bundle from target device.")
    _add_common_device_args(p_uninstall)
    p_uninstall.add_argument("--bundle", default=DEFAULT_BUNDLE_NAME, help="App bundle name.")
    p_uninstall.add_argument("-k", "--keep-data", action="store_true", help="Keep sandbox data.")

    p_start = sub.add_parser("start", help="Launch EntryAbility on target device.")
    _add_common_device_args(p_start)
    p_start.add_argument("--bundle", default=DEFAULT_BUNDLE_NAME, help="App bundle name.")
    p_start.add_argument("--ability", default=DEFAULT_ABILITY_NAME, help="Ability name.")
    p_start.add_argument("--stop-first", action="store_true", help="Force-stop before starting.")

    p_stop = sub.add_parser("stop", help="Force-stop app on target device.")
    _add_common_device_args(p_stop)
    p_stop.add_argument("--bundle", default=DEFAULT_BUNDLE_NAME, help="App bundle name.")

    p_lib = sub.add_parser(
        "push-libgame", help="Push local .work/ libgame.so into app sandbox filesDir."
    )
    _add_common_device_args(p_lib)
    p_lib.add_argument("--bundle", default=DEFAULT_BUNDLE_NAME, help="App bundle name.")
    p_lib.add_argument(
        "--ability",
        default=DEFAULT_ABILITY_NAME,
        help="Ability name used to warm sandbox if newly installed.",
    )
    p_lib.add_argument(
        "--src",
        default=str(DEFAULT_LIBGAME_SO),
        help="Path to local ARM64 libgame.so.",
    )
    p_lib.add_argument(
        "--remote-name",
        default="libgame.so",
        help="Destination relative path under sandbox filesDir (default: libgame.so).",
    )

    p_assets = sub.add_parser(
        "push-assets", help="Push local .work/ game assets directory into app sandbox filesDir."
    )
    _add_common_device_args(p_assets)
    p_assets.add_argument("--bundle", default=DEFAULT_BUNDLE_NAME, help="App bundle name.")
    p_assets.add_argument(
        "--ability",
        default=DEFAULT_ABILITY_NAME,
        help="Ability name used to warm sandbox if newly installed.",
    )
    p_assets.add_argument(
        "--src",
        default=str(DEFAULT_ASSETS_DIR),
        help="Path to local extracted assets directory.",
    )
    p_assets.add_argument(
        "--remote-subdir",
        default="",
        help="Destination subdirectory under sandbox filesDir (default: filesDir root).",
    )

    p_xml = sub.add_parser(
        "push-xml", help="Push local .work/ res/xml directory into app sandbox filesDir/res."
    )
    _add_common_device_args(p_xml)
    p_xml.add_argument("--bundle", default=DEFAULT_BUNDLE_NAME, help="App bundle name.")
    p_xml.add_argument(
        "--ability",
        default=DEFAULT_ABILITY_NAME,
        help="Ability name used to warm sandbox if newly installed.",
    )
    p_xml.add_argument(
        "--src",
        default=str(DEFAULT_RES_XML_DIR),
        help="Path to local extracted res/xml directory.",
    )
    p_xml.add_argument(
        "--remote-subdir",
        default="res",
        help="Destination subdirectory under sandbox filesDir (default: res).",
    )

    p_logs = sub.add_parser("logs", help="Capture or stream filtered hilog.")
    _add_common_device_args(p_logs)
    p_logs.add_argument("--bundle", default=DEFAULT_BUNDLE_NAME, help="App bundle name.")
    _add_hilog_filter_args(p_logs)

    p_run = sub.add_parser(
        "run", help="One-click deploy: install HAP, optionally push files, launch, and read hilog."
    )
    _add_common_device_args(p_run)
    p_run.add_argument("--hap", help="Path to .hap (defaults to signed HAP if present).")
    p_run.add_argument("--bundle", default=DEFAULT_BUNDLE_NAME, help="App bundle name.")
    p_run.add_argument("--ability", default=DEFAULT_ABILITY_NAME, help="Ability name.")
    p_run.add_argument("--skip-install", action="store_true", help="Skip HAP installation.")
    p_run.add_argument(
        "--with-libgame",
        action="store_true",
        help="Push local ARM64 libgame.so to sandbox filesDir before launch.",
    )
    p_run.add_argument("--libgame", help="Custom libgame.so path (implies --with-libgame).")
    p_run.add_argument(
        "--with-assets",
        action="store_true",
        help="Push local .work/ assets directory to sandbox filesDir before launch.",
    )
    p_run.add_argument("--assets", help="Custom assets directory path (implies --with-assets).")
    p_run.add_argument(
        "--with-xml",
        action="store_true",
        help="Push local .work/ res/xml directory to sandbox filesDir/res before launch.",
    )
    p_run.add_argument("--xml", help="Custom res/xml directory path (implies --with-xml).")
    p_run.add_argument(
        "--wait-seconds",
        type=float,
        default=1.5,
        help="Seconds to wait after launch before capturing logs (default: 1.5).",
    )
    _add_hilog_filter_args(p_run)

    return parser


def _resolve_target_for_command(client: HdcClient, requested: str | None) -> str | None:
    if requested:
        return client.resolve_target(requested)
    return client.resolve_target(None)


def main(argv: Sequence[str] | None = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)

    hdc_path = resolve_hdc_path(args.hdc)
    client = HdcClient(hdc_path, dry_run=args.dry_run)

    if args.command == "devices":
        targets = client.list_targets()
        if not args.dry_run:
            if not targets:
                print("(no devices connected)")
            else:
                for dev in targets:
                    print(dev)
        return 0

    target = _resolve_target_for_command(client, args.target)

    if args.command == "info":
        info = client.query_device_info(target=target)
        info["target"] = target or ""
        if args.json:
            print(json.dumps(info, indent=2, ensure_ascii=False))
        else:
            for key in ("target", "model", "os_version", "uname_m", "abi_list", "api_version"):
                print(f"{key}: {info.get(key, '')}")
        return 0

    if args.command == "install":
        hap_path = resolve_hap_path(args.hap)
        out = client.run(
            build_install_cmd(
                hdc_path,
                hap_path,
                target=target,
                replace=not args.no_replace,
                grant_permissions=args.grant,
            ),
            check_hdc_fail_marker=True,
        )
        if out:
            print(out)
        return 0

    if args.command == "uninstall":
        out = client.run(
            build_uninstall_cmd(
                hdc_path,
                args.bundle,
                target=target,
                keep_data=args.keep_data,
            ),
            check_hdc_fail_marker=True,
        )
        if out:
            print(out)
        return 0

    if args.command == "stop":
        out = client.run(build_force_stop_cmd(hdc_path, args.bundle, target=target))
        if out:
            print(out)
        return 0

    if args.command == "start":
        if args.stop_first:
            client.run(build_force_stop_cmd(hdc_path, args.bundle, target=target), check=False)
        out = client.run(
            build_start_ability_cmd(hdc_path, args.bundle, args.ability, target=target),
            check_hdc_fail_marker=True,
        )
        if out:
            print(out)
        return 0

    if args.command == "push-libgame":
        out = _push_to_sandbox(
            client,
            local_path=Path(args.src).expanduser().resolve(),
            bundle_name=args.bundle,
            remote_rel=args.remote_name,
            target=target,
            ability_name=args.ability,
        )
        if out:
            print(out)
        return 0

    if args.command in ("push-assets", "push-xml"):
        out = _push_to_sandbox(
            client,
            local_path=Path(args.src).expanduser().resolve(),
            bundle_name=args.bundle,
            remote_rel=args.remote_subdir,
            target=target,
            ability_name=args.ability,
        )
        if out:
            print(out)
        return 0

    if args.command == "logs":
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

    if args.command == "run":
        if args.clear:
            client.run(build_hilog_cmd(hdc_path, target=target, mode="clear"))

        if not args.skip_install:
            hap_path = resolve_hap_path(args.hap)
            out = client.run(
                build_install_cmd(hdc_path, hap_path, target=target, replace=True),
                check_hdc_fail_marker=True,
            )
            if out:
                print(out)

        client.run(build_force_stop_cmd(hdc_path, args.bundle, target=target), check=False)

        if args.with_libgame or args.libgame:
            lib_src = Path(args.libgame).expanduser().resolve() if args.libgame else DEFAULT_LIBGAME_SO
            out = _push_to_sandbox(
                client,
                local_path=lib_src,
                bundle_name=args.bundle,
                remote_rel="libgame.so",
                target=target,
                ability_name=args.ability,
            )
            if out:
                print(out)

        if args.with_assets or args.assets:
            assets_src = Path(args.assets).expanduser().resolve() if args.assets else DEFAULT_ASSETS_DIR
            out = _push_to_sandbox(
                client,
                local_path=assets_src,
                bundle_name=args.bundle,
                remote_rel="",
                target=target,
                ability_name=args.ability,
            )
            if out:
                print(out)

        if args.with_xml or args.xml or (
            (args.with_assets or args.assets) and DEFAULT_RES_XML_DIR.is_dir()
        ):
            xml_src = Path(args.xml).expanduser().resolve() if args.xml else DEFAULT_RES_XML_DIR
            out = _push_to_sandbox(
                client,
                local_path=xml_src,
                bundle_name=args.bundle,
                remote_rel="res",
                target=target,
                ability_name=args.ability,
            )
            if out:
                print(out)

        out = client.run(
            build_start_ability_cmd(hdc_path, args.bundle, args.ability, target=target),
            check_hdc_fail_marker=True,
        )
        if out:
            print(out)

        if not args.dry_run and args.wait_seconds > 0:
            time.sleep(args.wait_seconds)

        pids = list(args.pid)
        if (args.auto_pid or not pids) and not args.dry_run:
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
            clear_first=False,
        )

    parser.error(f"Unknown command: {args.command}")
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
