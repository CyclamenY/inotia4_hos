"""Pure hdc command builders, output parsers, and execution wrapper."""

from __future__ import annotations

import shlex
import subprocess
from collections.abc import Sequence
from dataclasses import dataclass
from pathlib import Path

SANDBOX_FILES_REL = "data/storage/el2/base/haps/entry/files"


class HdcCommandError(RuntimeError):
    """Raised when an hdc command fails."""

    def __init__(self, cmd: Sequence[str], returncode: int, output: str) -> None:
        self.cmd = list(cmd)
        self.returncode = returncode
        self.output = output
        rendered = " ".join(shlex.quote(part) for part in self.cmd)
        super().__init__(f"hdc command failed (rc={returncode}): {rendered}\n{output}".strip())


def parse_targets(output: str) -> list[str]:
    """Parse `hdc list targets` stdout into a clean list of device IDs."""
    targets: list[str] = []
    for raw_line in output.splitlines():
        line = raw_line.strip()
        if not line or line.lower() == "[empty]":
            continue
        # `hdc list targets -v` may include extra whitespace-separated columns.
        target_id = line.split()[0]
        if target_id not in targets:
            targets.append(target_id)
    return targets


def select_target(targets: Sequence[str], requested: str | None = None) -> str:
    """Select an active target device ID or raise a clear diagnostic error."""
    if requested:
        if targets and requested not in targets:
            available = ", ".join(targets)
            raise ValueError(
                f"Requested device '{requested}' is not in connected targets: {available}"
            )
        return requested
    if not targets:
        raise RuntimeError(
            "No HarmonyOS devices or emulators connected (`hdc list targets` is empty)."
        )
    if len(targets) > 1:
        available = ", ".join(targets)
        raise ValueError(
            f"Multiple targets connected ({available}); specify one with -t <device_id>."
        )
    return targets[0]


def parse_pidof_output(output: str) -> list[int]:
    """Extract numeric PIDs from `pidof <bundle>` output."""
    pids: list[int] = []
    for token in output.split():
        if token.isdigit():
            pids.append(int(token))
    return pids


def build_base_cmd(hdc_path: str, target: str | None = None) -> list[str]:
    cmd = [hdc_path]
    if target:
        cmd.extend(["-t", target])
    return cmd


def build_list_targets_cmd(hdc_path: str, *, verbose: bool = False) -> list[str]:
    cmd = [hdc_path, "list", "targets"]
    if verbose:
        cmd.append("-v")
    return cmd


def build_install_cmd(
    hdc_path: str,
    hap_path: str | Path,
    *,
    target: str | None = None,
    replace: bool = True,
    grant_permissions: bool = False,
) -> list[str]:
    cmd = build_base_cmd(hdc_path, target)
    cmd.append("install")
    if replace:
        cmd.append("-r")
    if grant_permissions:
        cmd.append("-g")
    cmd.append(str(hap_path))
    return cmd


def build_uninstall_cmd(
    hdc_path: str,
    bundle_name: str,
    *,
    target: str | None = None,
    keep_data: bool = False,
) -> list[str]:
    cmd = build_base_cmd(hdc_path, target)
    cmd.append("uninstall")
    if keep_data:
        cmd.append("-k")
    cmd.append(bundle_name)
    return cmd


def build_shell_cmd(
    hdc_path: str,
    shell_args: Sequence[str],
    *,
    target: str | None = None,
    bundle_name: str | None = None,
) -> list[str]:
    cmd = build_base_cmd(hdc_path, target)
    cmd.append("shell")
    if bundle_name:
        cmd.extend(["-b", bundle_name])
    cmd.extend(shell_args)
    return cmd


def build_start_ability_cmd(
    hdc_path: str,
    bundle_name: str,
    ability_name: str,
    *,
    target: str | None = None,
) -> list[str]:
    return build_shell_cmd(
        hdc_path,
        ["aa", "start", "-a", ability_name, "-b", bundle_name],
        target=target,
    )


def build_force_stop_cmd(
    hdc_path: str,
    bundle_name: str,
    *,
    target: str | None = None,
) -> list[str]:
    return build_shell_cmd(
        hdc_path,
        ["aa", "force-stop", bundle_name],
        target=target,
    )


def build_pidof_cmd(
    hdc_path: str,
    bundle_name: str,
    *,
    target: str | None = None,
) -> list[str]:
    return build_shell_cmd(hdc_path, ["pidof", bundle_name], target=target)


def build_sandbox_remote_path(
    remote_rel: str = "",
    *,
    base_rel: str = SANDBOX_FILES_REL,
) -> str:
    """Build a safe POSIX relative path under the app debug sandbox filesDir."""
    base = base_rel.strip("/")
    cleaned = remote_rel.replace("\\", "/").strip("/")
    if not cleaned:
        return base
    parts = [part for part in cleaned.split("/") if part not in ("", ".")]
    if any(part == ".." for part in parts):
        raise ValueError(f"Unsafe sandbox relative path: {remote_rel!r}")
    return f"{base}/{'/'.join(parts)}" if parts else base


def build_mkdir_sandbox_cmd(
    hdc_path: str,
    bundle_name: str,
    remote_dir: str = SANDBOX_FILES_REL,
    *,
    target: str | None = None,
) -> list[str]:
    return build_shell_cmd(
        hdc_path,
        ["mkdir", "-p", remote_dir],
        target=target,
        bundle_name=bundle_name,
    )


def build_file_send_cmd(
    hdc_path: str,
    local_path: str | Path,
    remote_path: str,
    *,
    target: str | None = None,
    bundle_name: str | None = None,
    compress: bool = False,
) -> list[str]:
    cmd = build_base_cmd(hdc_path, target)
    cmd.extend(["file", "send"])
    if compress:
        cmd.append("-z")
    if bundle_name:
        cmd.extend(["-b", bundle_name])
    cmd.extend([str(local_path), remote_path])
    return cmd


def build_device_info_commands(
    hdc_path: str,
    *,
    target: str | None = None,
) -> dict[str, list[str]]:
    """Build shell commands used to verify ABI, arch, and OS version."""
    return {
        "uname_m": build_shell_cmd(hdc_path, ["uname", "-m"], target=target),
        "abi_list": build_shell_cmd(
            hdc_path, ["param", "get", "const.product.cpu.abilist"], target=target
        ),
        "api_version": build_shell_cmd(
            hdc_path, ["param", "get", "const.ohos.apiversion"], target=target
        ),
        "model": build_shell_cmd(
            hdc_path, ["param", "get", "const.product.model"], target=target
        ),
        "os_version": build_shell_cmd(
            hdc_path, ["param", "get", "const.product.software.version"], target=target
        ),
    }


def _output_indicates_hdc_failure(output: str) -> bool:
    for line in output.splitlines():
        stripped = line.strip()
        if stripped.startswith("[Fail]") or stripped.startswith("error:"):
            return True
    return False


@dataclass
class HdcClient:
    """Thin subprocess wrapper for executing hdc commands."""

    hdc_path: str
    dry_run: bool = False

    def run(
        self,
        cmd: Sequence[str],
        *,
        check: bool = True,
        check_hdc_fail_marker: bool = False,
    ) -> str:
        if self.dry_run:
            print("[dry-run]", " ".join(shlex.quote(part) for part in cmd))
            return ""
        completed = subprocess.run(
            list(cmd),
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
        )
        combined = "\n".join(
            part for part in (completed.stdout.strip(), completed.stderr.strip()) if part
        )
        failed = completed.returncode != 0 or (
            check_hdc_fail_marker and _output_indicates_hdc_failure(combined)
        )
        if check and failed:
            raise HdcCommandError(cmd, completed.returncode, combined)
        return combined

    def list_targets(self) -> list[str]:
        if self.dry_run:
            self.run(build_list_targets_cmd(self.hdc_path))
            return []
        output = self.run(build_list_targets_cmd(self.hdc_path))
        return parse_targets(output)

    def resolve_target(self, requested: str | None = None) -> str | None:
        if self.dry_run:
            return requested
        targets = self.list_targets()
        return select_target(targets, requested)

    def query_device_info(self, target: str | None = None) -> dict[str, str]:
        commands = build_device_info_commands(self.hdc_path, target=target)
        return {key: self.run(cmd).strip() for key, cmd in commands.items()}

    def query_pids(self, bundle_name: str, target: str | None = None) -> list[int]:
        output = self.run(build_pidof_cmd(self.hdc_path, bundle_name, target=target), check=False)
        return parse_pidof_output(output)
