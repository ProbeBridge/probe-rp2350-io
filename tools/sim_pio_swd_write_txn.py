#!/usr/bin/env python3
from __future__ import annotations

import argparse
import dataclasses
import pathlib
import re
import sys


ACK_BITS = {
    "ok": [1, 0, 0],
    "wait": [0, 1, 0],
    "fault": [0, 0, 1],
    "zero": [0, 0, 0],
}


@dataclasses.dataclass
class Instr:
    op: str
    args: list[str]
    label: str | None
    text: str
    side: int | None
    delay: int


@dataclasses.dataclass
class Program:
    instructions: list[Instr]
    labels: dict[str, int]
    wrap_target: int
    wrap: int


class PioSimError(RuntimeError):
    pass


def strip_comment(line: str) -> str:
    return line.split(";", 1)[0].strip()


def parse_program(path: pathlib.Path, name: str) -> Program:
    lines = path.read_text(encoding="utf-8").splitlines()
    in_program = False
    instructions: list[Instr] = []
    labels: dict[str, int] = {}
    wrap_target: int | None = None
    wrap: int | None = None

    for raw in lines:
        line = strip_comment(raw)
        if not line:
            continue
        if line.startswith(".program "):
            in_program = line.split(None, 1)[1] == name
            continue
        if not in_program:
            continue
        if line.startswith(".program "):
            break
        if line.startswith(".side_set"):
            continue
        if line == ".wrap_target":
            wrap_target = len(instructions)
            continue
        if line == ".wrap":
            wrap = len(instructions) - 1
            continue
        if line.startswith("."):
            continue
        if line.endswith(":"):
            labels[line[:-1]] = len(instructions)
            continue

        delay = 0
        delay_match = re.search(r"\s+\[(\d+)\]\s*$", line)
        if delay_match:
            delay = int(delay_match.group(1))
            line = line[: delay_match.start()].strip()

        side = None
        side_match = re.search(r"\s+side\s+([01])\s*$", line)
        if side_match:
            side = int(side_match.group(1))
            line = line[: side_match.start()].strip()

        op, _, arg_text = line.partition(" ")
        args = [arg for arg in arg_text.replace(",", " ").split() if arg]
        instructions.append(Instr(op=op, args=args, label=None, text=raw.strip(), side=side, delay=delay))

    if not instructions:
        raise PioSimError(f"program {name!r} not found in {path}")
    if wrap_target is None or wrap is None:
        raise PioSimError(f"program {name!r} has no .wrap_target/.wrap")

    return Program(instructions=instructions, labels=labels, wrap_target=wrap_target, wrap=wrap)


class WriteTxnSim:
    def __init__(
        self,
        program: Program,
        ack_names: list[str],
        tx_words: list[int],
        start_pc: int | None = None,
        isr: int = 0,
        y: int = 0,
        autopull_threshold: int = 0,
    ):
        self.program = program
        self.pc = program.wrap_target if start_pc is None else start_pc
        self.tx_fifo = list(tx_words)
        self.osr = 0
        self.isr = isr & 0xFFFFFFFF
        self.x = 0
        self.y = y & 0xFFFFFFFF
        self.pins = 1
        self.pindirs = 0
        self.irq: list[int] = []
        self.blocked = False
        self.trace: list[str] = []
        self.ack_bits: list[int] = []
        for name in ack_names:
            try:
                self.ack_bits.extend(ACK_BITS[name.lower()])
            except KeyError as exc:
                raise PioSimError(f"unknown ACK name {name!r}") from exc
        self.ack_sample_count = 0
        self.autopull_threshold = autopull_threshold
        self.out_count = 0
        self.swclk = 1
        self.swdio = 1
        self.oe = 1
        self.irq0 = 0
        self.irq1 = 0
        self.time = 0
        self.target_phase = -1
        self.ack_txn_index = 0
        self.ack_base_index = 0
        self.wave: list[tuple[int, int, int, int, int, int]] = []
        self.record_wave()

    def record_wave(self) -> None:
        state = (self.time, self.swclk, self.swdio, self.oe, self.irq0, self.irq1)
        if not self.wave or self.wave[-1][1:] != state[1:]:
            self.wave.append(state)

    def target_bit_for_phase(self, phase: int) -> int:
        if phase <= 0:
            return 1
        ack_index = self.ack_base_index + phase - 1
        if ack_index < len(self.ack_bits):
            return self.ack_bits[ack_index]
        return 1

    def apply_side(self, side: int | None) -> None:
        if side is None:
            return
        old_swclk = self.swclk
        self.swclk = side
        if not self.oe and old_swclk == 1 and self.swclk == 0:
            self.target_phase += 1
            self.swdio = self.target_bit_for_phase(self.target_phase)

    def read_pin(self) -> int:
        bit = self.swdio if not self.oe else self.pins
        self.ack_sample_count += 1
        return bit

    def pull(self) -> bool:
        if not self.tx_fifo:
            self.blocked = True
            return False
        self.osr = self.tx_fifo.pop(0) & 0xFFFFFFFF
        self.out_count = 0
        return True

    def shift_out(self) -> int:
        bit = self.osr & 1
        self.osr = (self.osr >> 1) & 0x7FFFFFFF
        self.out_count += 1
        if self.autopull_threshold and self.out_count >= self.autopull_threshold:
            self.pull()
        return bit

    def set_dest(self, dest: str, value: int) -> None:
        if dest == "x":
            self.x = value & 0xFFFFFFFF
        elif dest == "y":
            self.y = value & 0xFFFFFFFF
        elif dest == "pins":
            self.pins = value & 1
            if self.oe:
                self.swdio = self.pins
        elif dest == "pindirs":
            old_oe = self.oe
            self.pindirs = value & 1
            self.oe = self.pindirs
            if self.oe:
                self.swdio = self.pins
                self.target_phase = -1
            elif old_oe:
                self.target_phase = -1
                self.ack_base_index = self.ack_txn_index * 3
                self.ack_txn_index += 1
        else:
            raise PioSimError(f"unsupported set destination {dest!r}")

    def mov_dest(self, dest: str, src: str) -> None:
        value = {
            "osr": self.osr,
            "isr": self.isr,
            "x": self.x,
            "y": self.y,
            "null": 0,
        }.get(src)
        if value is None:
            raise PioSimError(f"unsupported mov source {src!r}")
        if dest == "osr":
            self.osr = value & 0xFFFFFFFF
        elif dest == "isr":
            self.isr = value & 0xFFFFFFFF
        elif dest == "x":
            self.x = value & 0xFFFFFFFF
        elif dest == "y":
            self.y = value & 0xFFFFFFFF
        else:
            raise PioSimError(f"unsupported mov destination {dest!r}")

    def step(self) -> None:
        instr = self.program.instructions[self.pc]
        old_pc = self.pc
        next_pc = self.pc + 1
        detail = ""
        self.time += 1
        self.irq0 = 0
        self.irq1 = 0
        self.apply_side(instr.side)

        if instr.op == "pull":
            if not self.pull():
                self.trace.append(f"pc={old_pc:02d} BLOCK pull")
                self.record_wave()
                return
            detail = f"osr=0x{self.osr:08x}"
        elif instr.op == "set":
            if len(instr.args) != 2:
                raise PioSimError(f"bad set args at pc {old_pc}: {instr.args}")
            self.set_dest(instr.args[0], int(instr.args[1], 0))
            detail = f"{instr.args[0]}={int(instr.args[1], 0)}"
        elif instr.op == "mov":
            if len(instr.args) != 2:
                raise PioSimError(f"bad mov args at pc {old_pc}: {instr.args}")
            self.mov_dest(instr.args[0], instr.args[1])
            detail = f"{instr.args[0]}<-{instr.args[1]}"
            if instr.args[0] == "osr":
                self.out_count = 0
        elif instr.op == "out":
            if instr.args != ["pins", "1"]:
                raise PioSimError(f"unsupported out at pc {old_pc}: {instr.args}")
            self.pins = self.shift_out()
            if self.oe:
                self.swdio = self.pins
            detail = f"pin={self.pins}"
        elif instr.op == "jmp":
            cond = "always"
            target_arg = instr.args[0]
            jump = True
            if len(instr.args) == 2:
                cond = instr.args[0]
                target_arg = instr.args[1]
                if cond == "pin":
                    pin = self.read_pin()
                    jump = pin != 0
                    detail = f"pin={pin}"
                elif cond == "x--":
                    jump = self.x != 0
                    if self.x:
                        self.x = (self.x - 1) & 0xFFFFFFFF
                    detail = f"x={self.x} jump={int(jump)}"
                elif cond == "y--":
                    jump = self.y != 0
                    if self.y:
                        self.y = (self.y - 1) & 0xFFFFFFFF
                    detail = f"y={self.y} jump={int(jump)}"
                else:
                    raise PioSimError(f"unsupported jmp condition {cond!r} at pc {old_pc}")
            if jump:
                try:
                    next_pc = self.program.labels[target_arg]
                except KeyError as exc:
                    raise PioSimError(f"unknown jmp target {target_arg!r} at pc {old_pc}") from exc
        elif instr.op == "nop":
            pass
        elif instr.op == "irq":
            wait = False
            irq_arg = instr.args[0]
            if len(instr.args) == 2 and instr.args[0] == "wait":
                wait = True
                irq_arg = instr.args[1]
            index = int(irq_arg, 0)
            self.irq.append(index)
            if index == 0:
                self.irq0 = 1
            elif index == 1:
                self.irq1 = 1
            detail = f"irq={index}"
            if wait:
                self.blocked = True
                detail += " wait"
        else:
            raise PioSimError(f"unsupported op {instr.op!r} at pc {old_pc}: {instr.text}")

        if next_pc == self.program.wrap + 1:
            next_pc = self.program.wrap_target
        self.trace.append(
            f"pc={old_pc:02d}->{next_pc:02d} {instr.text:<32} side={instr.side} delay={instr.delay} {detail}".rstrip()
        )
        self.pc = next_pc
        self.record_wave()
        for _ in range(instr.delay):
            self.time += 1
            self.record_wave()

    def run(self, max_steps: int) -> None:
        for _ in range(max_steps):
            if self.blocked:
                return
            self.step()
        raise PioSimError(f"simulation did not stop within {max_steps} steps")

    def write_vcd(self, path: pathlib.Path) -> None:
        ids = {
            "swclk": "!",
            "swdio": "\"",
            "oe": "#",
            "irq0": "$",
            "irq1": "%",
        }
        with path.open("w", encoding="ascii", newline="\n") as fh:
            fh.write("$date\n    generated by sim_pio_swd_write_txn.py\n$end\n")
            fh.write("$version\n    rp2350 swd write pio simulator\n$end\n")
            fh.write("$timescale 1 ns $end\n")
            fh.write("$scope module pio $end\n")
            for name, ident in ids.items():
                fh.write(f"$var wire 1 {ident} {name} $end\n")
            fh.write("$upscope $end\n$enddefinitions $end\n")
            last = None
            for time, swclk, swdio, oe, irq0, irq1 in self.wave:
                values = {
                    "swclk": swclk,
                    "swdio": swdio,
                    "oe": oe,
                    "irq0": irq0,
                    "irq1": irq1,
                }
                if last is None or values != last:
                    fh.write(f"#{time}\n")
                    for name, ident in ids.items():
                        if last is None or values[name] != last[name]:
                            fh.write(f"{values[name]}{ident}\n")
                    last = values


def make_request(ap: bool, read: bool, addr: int) -> int:
    a2 = (addr >> 2) & 1
    a3 = (addr >> 3) & 1
    parity = int(ap) ^ int(read) ^ a2 ^ a3
    return 1 | (int(ap) << 1) | (int(read) << 2) | (a2 << 3) | (a3 << 4) | (parity << 5) | (1 << 7)


def main() -> int:
    parser = argparse.ArgumentParser(description="Lightweight simulator for pio/swd_pio.pio swd_write_txn.")
    parser.add_argument("--pio", default=str(pathlib.Path(__file__).resolve().parents[1] / "pio" / "swd_pio.pio"))
    parser.add_argument("--ack", default="ok", help="Comma-separated ACK sequence: ok,wait,fault,zero")
    parser.add_argument("--addr", type=lambda x: int(x, 0), default=0x0C)
    parser.add_argument("--ap", action="store_true")
    parser.add_argument("--data", type=lambda x: int(x, 0), default=0x12345678)
    parser.add_argument("--parity", type=int, choices=[0, 1], default=None)
    parser.add_argument("--max-steps", type=int, default=300)
    parser.add_argument("--autopull-threshold", type=int, default=0)
    parser.add_argument("--y", type=lambda x: int(x, 0), default=0, help="Initial Y scratch value, used as retry counter.")
    parser.add_argument("--vcd", type=pathlib.Path)
    parser.add_argument("--trace", action="store_true")
    args = parser.parse_args()

    pio_path = pathlib.Path(args.pio).resolve()
    program = parse_program(pio_path, "swd_write_txn")
    parity = args.parity
    if parity is None:
        parity = int(args.data.bit_count() & 1)
    tx_words = [make_request(args.ap, False, args.addr), args.data, parity]
    sim = WriteTxnSim(
        program,
        [part.strip() for part in args.ack.split(",") if part.strip()],
        tx_words,
        y=args.y,
        autopull_threshold=args.autopull_threshold,
    )
    sim.run(args.max_steps)
    if args.vcd:
        args.vcd.parent.mkdir(parents=True, exist_ok=True)
        sim.write_vcd(args.vcd)

    print(f"program=swd_write_txn wrap_target={program.wrap_target} wrap={program.wrap} instr={len(program.instructions)}")
    print(f"ack={args.ack} irq={sim.irq} blocked={sim.blocked} pc={sim.pc} tx_fifo={len(sim.tx_fifo)} ack_samples={sim.ack_sample_count}")
    print(f"osr=0x{sim.osr:08x} isr=0x{sim.isr:08x} x=0x{sim.x:08x} y=0x{sim.y:08x} pins={sim.pins} pindirs={sim.pindirs}")
    if args.vcd:
        print(f"vcd={args.vcd}")
    if args.trace:
        for line in sim.trace:
            print(line)
    return 0 if sim.blocked else 1


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except PioSimError as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(2)
