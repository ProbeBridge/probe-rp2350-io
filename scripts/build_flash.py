#!/usr/bin/env python3
from __future__ import annotations

import argparse
import subprocess
import sys
import time
from pathlib import Path


PROJECT = Path(__file__).resolve().parents[1]
RPI_PICO_ROOT = Path(r"G:\agent_test_project\rpi_pico")


TARGETS = {
    "rp2350": {
        "project": PROJECT,
        "target": "rp2350_swd_bench",
        "flash": RPI_PICO_ROOT / "skill" / "pico-i2c-bridge" / "scripts" / "flash_rp2350.py",
        "boot": RPI_PICO_ROOT / "skill" / "pico-i2c-bridge" / "scripts" / "enter_usb_boot.py",
        "volume": "RP2350",
    },
}


def run(cmd: list[str], cwd: Path | None = None, allow_fail: bool = False, dry_run: bool = False) -> int:
    print("+", " ".join(str(x) for x in cmd))
    if dry_run:
        return 0

    cp = subprocess.run(cmd, cwd=str(cwd) if cwd else None)
    if cp.returncode != 0 and not allow_fail:
        raise SystemExit(cp.returncode)
    return cp.returncode


def volume_exists(label: str) -> bool:
    ps = (
        "Get-Volume | "
        f"Where-Object {{ $_.FileSystemLabel -eq '{label}' }} | "
        "Select-Object -First 1 -ExpandProperty DriveLetter"
    )
    cp = subprocess.run(["powershell", "-NoProfile", "-Command", ps], capture_output=True, text=True)
    return bool(cp.stdout.strip())


def wait_for_volume(label: str, timeout_s: float = 10.0) -> bool:
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        if volume_exists(label):
            return True
        time.sleep(0.25)
    return False


def main() -> int:
    parser = argparse.ArgumentParser(description="Build and flash the RP2350 SWD benchmark.")
    parser.add_argument("target", choices=TARGETS.keys())
    parser.add_argument("--board", default="pico2")
    parser.add_argument("--uf2-family", default="auto")
    parser.add_argument("--skip-build", action="store_true")
    parser.add_argument("--skip-boot", action="store_true")
    parser.add_argument("--debug-marker", action="store_true")
    parser.add_argument("--read5cyc", action="store_true")
    parser.add_argument("--dry-run", action="store_true")
    args = parser.parse_args()

    target = TARGETS[args.target]
    uf2 = target["project"] / "build" / args.board / f"{target['target']}.uf2"

    if not args.skip_build:
        build_cmd = [
            "powershell",
            "-NoProfile",
            "-ExecutionPolicy",
            "Bypass",
            "-File",
            str(target["project"] / "build.ps1"),
            "-Board",
            args.board,
            "-Uf2Family",
            args.uf2_family,
        ]
        if args.debug_marker:
            build_cmd.append("-DebugMarker")
        if args.read5cyc:
            build_cmd.append("-Read5Cyc")
        run(build_cmd, cwd=target["project"], dry_run=args.dry_run)

    if not args.dry_run and not uf2.exists():
        raise SystemExit(f"UF2 not found: {uf2}")

    if not args.skip_boot and (args.dry_run or not volume_exists(target["volume"])):
        run([sys.executable, str(target["boot"]), args.target], cwd=RPI_PICO_ROOT, allow_fail=True, dry_run=args.dry_run)
        if not args.dry_run and not wait_for_volume(target["volume"], 10.0):
            raise SystemExit(f"{target['volume']} volume did not appear after HID usb-boot")

    run([sys.executable, str(target["flash"]), "--uf2", str(uf2)], cwd=RPI_PICO_ROOT, dry_run=args.dry_run)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
