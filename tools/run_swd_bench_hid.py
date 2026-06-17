#!/usr/bin/env python3
from __future__ import annotations

import argparse
import pathlib
import subprocess
import sys
import time

import hid
import serial
import serial.tools.list_ports


VID = 0xCAFE
PID_RP2350 = 0x4004
REPORT_SIZE = 64
MAGIC = b"PICOBOOT"
CMD_START_TEST = 0x20
CMD_WRITE_BENCH_TEST = 0x23
CMD_READ_BENCH_TEST = 0x24
CMD_BY_MODE = {
    "rw": CMD_START_TEST,
    "write": CMD_WRITE_BENCH_TEST,
    "read": CMD_READ_BENCH_TEST,
}
TARGET_BY_NAME = {
    "auto": 0,
    "l452": 1,
    "h750": 2,
}


def find_serial_port(vid: int, pid: int) -> str | None:
    vidpid = f"VID:PID={vid:04X}:{pid:04X}"
    for port in serial.tools.list_ports.comports():
        if vidpid in (port.hwid or "").upper():
            return port.device
    return None


def wait_serial_port(vid: int, pid: int, timeout_s: float) -> str:
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        port = find_serial_port(vid, pid)
        if port:
            return port
        time.sleep(0.05)
    raise RuntimeError(f"CDC port not found for VID:PID={vid:04x}:{pid:04x}")


def send_hid_command(vid: int, pid: int, command: int, target_id: int) -> None:
    devices = list(hid.enumerate(vid, pid))
    if not devices:
        raise RuntimeError(f"HID device not found for VID:PID={vid:04x}:{pid:04x}")

    dev = hid.device()
    dev.open_path(devices[0]["path"])
    try:
        report = bytearray([0]) + bytearray(REPORT_SIZE)
        report[1:1 + len(MAGIC)] = MAGIC
        report[1 + len(MAGIC)] = command & 0xFF
        report[10 + len(MAGIC)] = target_id & 0xFF
        written = dev.write(report)
        if written < 0:
            raise RuntimeError(f"HID write failed: {written}")
    finally:
        dev.close()


def run_flash(project_dir: pathlib.Path) -> None:
    cmd = [
        "powershell",
        "-NoProfile",
        "-ExecutionPolicy",
        "Bypass",
        "-File",
        ".\\build_flash.ps1",
        "-Board",
        "pico2",
        "-Uf2Family",
        "auto",
    ]
    proc = subprocess.run(
        cmd,
        cwd=project_dir,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        errors="replace",
        timeout=120,
    )
    print(proc.stdout, end="")
    if proc.returncode != 0:
        raise RuntimeError(f"flash failed: rc={proc.returncode}")


def read_log(port: str,
             command: int,
             mode: str,
             target: str,
             timeout_s: float,
             output: pathlib.Path | None) -> int:
    lines: list[str] = []
    deadline = time.time() + timeout_s

    with serial.Serial(port, 115200, timeout=0.05) as ser:
        time.sleep(0.2)
        ser.reset_input_buffer()
        send_hid_command(VID, PID_RP2350, command, TARGET_BY_NAME[target])
        print(f"sent HID {mode} command 0x{command:02x} target={target} after opening {port}")

        while time.time() < deadline:
            data = ser.read(4096)
            if not data:
                continue
            text = data.decode("utf-8", "replace")
            print(text, end="")
            lines.append(text)
            if "Done. Send HID command" in text:
                break

    if output:
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text("".join(lines), encoding="utf-8", errors="replace")
        print(f"\nwrote log: {output}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Open RP2350 CDC first, then start SWD benchmark via HID.")
    parser.add_argument("--project-dir", default=str(pathlib.Path(__file__).resolve().parents[1]))
    parser.add_argument("--mode", choices=sorted(CMD_BY_MODE), default="rw",
                        help="Benchmark mode for the built-in frequency sweep.")
    parser.add_argument("--target", choices=sorted(TARGET_BY_NAME), default="h750",
                        help="Target profile sent to firmware. Default: h750.")
    parser.add_argument("--flash", action="store_true", help="Build and USB-flash before running.")
    parser.add_argument("--timeout", type=float, default=20.0)
    parser.add_argument("--port-timeout", type=float, default=10.0)
    parser.add_argument("--output", default="capture/swd_bench_hid.log")
    args = parser.parse_args()

    project_dir = pathlib.Path(args.project_dir).resolve()
    if args.flash:
        run_flash(project_dir)

    port = wait_serial_port(VID, PID_RP2350, args.port_timeout)
    output = project_dir / args.output if args.output else None
    return read_log(port, CMD_BY_MODE[args.mode], args.mode, args.target, args.timeout, output)


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
