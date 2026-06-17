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
CMD_AP_DIAG_TEST = 0x25
CMD_BY_MODE = {
    "rw": CMD_START_TEST,
    "write": CMD_WRITE_BENCH_TEST,
    "read": CMD_READ_BENCH_TEST,
    "diag": CMD_AP_DIAG_TEST,
}
TARGET_BY_NAME = {
    "auto": 0,
    "l452": 1,
    "h750": 2,
}


def parse_frequency(text: str) -> int:
    value = text.strip().lower().replace("_", "")
    multipliers = (
        ("mhz", 1_000_000),
        ("m", 1_000_000),
        ("khz", 1_000),
        ("k", 1_000),
        ("hz", 1),
    )
    for suffix, multiplier in multipliers:
        if value.endswith(suffix):
            number = float(value[: -len(suffix)])
            hz = int(number * multiplier)
            break
    else:
        hz = int(value, 0)

    if hz <= 0 or hz > 100_000_000:
        raise argparse.ArgumentTypeError("SWD frequency must be 1 Hz..100 MHz")
    return hz


def parse_u32(text: str) -> int:
    value = int(text.strip().replace("_", ""), 0)
    if value < 0 or value > 0xFFFFFFFF:
        raise argparse.ArgumentTypeError("value must fit in uint32")
    return value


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


def send_hid_start(vid: int,
                   pid: int,
                   command: int,
                   swd_hz: int,
                   connect_hz: int,
                   target_id: int) -> None:
    devices = list(hid.enumerate(vid, pid))
    if not devices:
        raise RuntimeError(f"HID device not found for VID:PID={vid:04x}:{pid:04x}")

    dev = hid.device()
    dev.open_path(devices[0]["path"])
    try:
        report = bytearray([0]) + bytearray(REPORT_SIZE)
        report[1:1 + len(MAGIC)] = MAGIC
        report[1 + len(MAGIC)] = command & 0xFF
        report[2 + len(MAGIC):6 + len(MAGIC)] = swd_hz.to_bytes(4, "little")
        report[6 + len(MAGIC):10 + len(MAGIC)] = connect_hz.to_bytes(4, "little")
        report[10 + len(MAGIC)] = target_id & 0xFF
        written = dev.write(report)
        if written < 0:
            raise RuntimeError(f"HID write failed: {written}")
    finally:
        dev.close()


def run_flash(project_dir: pathlib.Path, debug_marker: bool) -> None:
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
    if debug_marker:
        cmd.append("-DebugMarker")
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
             swd_hz: int,
             connect_hz: int,
             timeout_s: float,
             output: pathlib.Path | None) -> int:
    lines: list[str] = []
    deadline = time.time() + timeout_s

    with serial.Serial(port, 115200, timeout=0.05) as ser:
        time.sleep(0.2)
        ser.reset_input_buffer()
        send_hid_start(VID, PID_RP2350, command, swd_hz, connect_hz, TARGET_BY_NAME[target])
        print(
            f"sent HID {mode} command 0x{command:02x} target={target} "
            f"swd_hz={swd_hz} connect_hz={connect_hz} after opening {port}"
        )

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
    parser = argparse.ArgumentParser(description="Run one RP2350 SWD benchmark frequency via CDC+HID.")
    parser.add_argument("--project-dir", default=str(pathlib.Path(__file__).resolve().parents[1]))
    parser.add_argument("--swd-freq", type=parse_frequency, default=parse_frequency("17MHz"))
    parser.add_argument("--connect-freq", type=parse_frequency, default=parse_frequency("1MHz"),
                        help="SWD frequency used for reset-halt and target init before the benchmark.")
    parser.add_argument("--mode", choices=sorted(CMD_BY_MODE), default="rw",
                        help="Mode: rw keeps the legacy flow; write/read run isolated bursts; diag runs the AP transaction diagnostic.")
    parser.add_argument("--target", choices=sorted(TARGET_BY_NAME), default="h750",
                        help="Target profile sent to firmware. Default: h750.")
    parser.add_argument("--direct-connect", action="store_true",
                        help="Use --swd-freq for the initial reset-halt/init phase too.")
    parser.add_argument("--tar-addr", type=parse_u32, default=0xE000ED00,
                        help=("For --mode diag, AP TAR address to write. Default: CPUID 0xE000ED00. "
                              "Sentinels: 0xffffffff = DP power-up only, "
                              "0xfffffffe = OpenOCD-style sticky-clear power-up, "
                              "0xfffffffd = debug-reset pulse diagnostic, "
                              "0xfffffffc = hbprobe captured DP power-up sequence, "
                              "0xfffffffb = same with RP2350 NRST released Hi-Z."))
    parser.add_argument("--flash", action="store_true", help="Build and USB-flash before running. Default: do not flash.")
    parser.add_argument("--debug-marker", action="store_true", help="With --flash, build firmware that drives IO16/CH15 around PIO SWD phases.")
    parser.add_argument("--timeout", type=float, default=20.0)
    parser.add_argument("--port-timeout", type=float, default=10.0)
    parser.add_argument("--output", default="capture/swd_single_hid.log")
    args = parser.parse_args()

    project_dir = pathlib.Path(args.project_dir).resolve()
    if args.flash:
        run_flash(project_dir, args.debug_marker)

    port = wait_serial_port(VID, PID_RP2350, args.port_timeout)
    output = project_dir / args.output if args.output else None
    command = CMD_BY_MODE[args.mode]
    connect_hz = args.tar_addr if command == CMD_AP_DIAG_TEST else (
        args.swd_freq if args.direct_connect else args.connect_freq
    )
    return read_log(port, command, args.mode, args.target, args.swd_freq, connect_hz, args.timeout, output)


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
