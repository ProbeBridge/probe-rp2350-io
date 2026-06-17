# H750 DP power-up diagnostics

## Goal

Return to the connect/reset-halt blocker and isolate whether the first failure is:

- SWD protocol/ACK sampling,
- AP transaction side effects,
- or DP debug power-up state.

## Changes

Extended HID command `0x25` / `--mode diag` with DP-only sentinel addresses:

```text
--tar-addr 0xffffffff  DP power-up only
--tar-addr 0xfffffffe  OpenOCD-style sticky-clear power-up
--tar-addr 0xfffffffd  debug-reset pulse diagnostic
```

Also reset SWD statistics at the start of each diagnostic so `diag_stats` reports only the current run.

## Verification

Build and USB flash passed:

```text
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File .\build_flash.ps1 -SkipBuild
```

### DP-only power-up

Command:

```powershell
python .\tools\run_swd_single_hid.py --mode diag --swd-freq 1MHz --tar-addr 0xffffffff
```

Result:

```text
DP_IDCODE      ok=1 ack=0x01 value=0x6ba02477
DP_ABORT_1F    ok=1 ack=0x01 value=0x0000001f
DP_SELECT_0    ok=1 ack=0x01 value=0x00000000
DP_CTRL_WRITE  ok=1 ack=0x01 value=0x50000000
DP_CTRL_READ   ok=0 ack=0x01 value=0x08000040
DP_CTRL_POLL   ok=0 ack=0x01 value=0x08000040 repeated
diag_stats ok=11 wait=0 fault=0 proto=0 parity=0
```

This is a clean DP-level result: no illegal ACK appears, but `CDBGPWRUPACK` never sets.

### OpenOCD-style sticky clear

Command:

```powershell
python .\tools\run_swd_single_hid.py --mode diag --swd-freq 1MHz --tar-addr 0xfffffffe
```

Result:

```text
DP_CTRL_WRITE  ok=1 ack=0x01 value=0x50000022
DP_CTRL_READ   ok=0 ack=0x01 value=0x08000044
DP_CTRL_WRITE2 ok=1 ack=0x01 value=0x50000000
DP_CTRL_POLL   ok=0 ack=0x01 value=0x08000040 repeated
```

Adding `SSTICKYERR | SSTICKYORUN` to the initial `CTRL/STAT` write does not make `CDBGPWRUPACK` appear.

### Debug reset pulse

Command:

```powershell
python .\tools\run_swd_single_hid.py --mode diag --swd-freq 1MHz --tar-addr 0xfffffffd
```

Result:

```text
DP_DBGRESET    ok=1 ack=0x01 value=0x54000000
DP_CTRL_READ   ok=0 ack=0x07
diag_stats ok=4 wait=0 fault=0 proto=1 parity=0
```

Explicitly asserting `CDBGRSTREQ` makes the following DP read return illegal ACK, so it is not a useful recovery path in the current state.

## Conclusion

The earliest reproducible blocker is now isolated to DP debug power-up:

- DP IDCODE is stable.
- DP writes ACK OK.
- DP `CTRL/STAT` reads ACK OK in the normal DP-only path.
- `CTRL/STAT` remains `0x08000040`, so `CDBGPWRUPACK` is absent.
- Illegal ACKs appear later when AP/reset-halt logic continues despite debug power-up not being acknowledged.

This means the next fix should stop treating AP-side illegal ACKs as the root cause. They are downstream of the DP power-up failure.

## Next Plan

1. Compare this DP power-up behavior against OpenOCD on the same H750 hardware, especially whether OpenOCD can obtain `CDBGPWRUPACK`.
2. If OpenOCD succeeds, capture its first SWD connect sequence and compare line reset / JTAG-to-SWD / CTRL/STAT timing.
3. If OpenOCD also fails, inspect target-side debug power/reset state: NRST, BOOT, VDD/VCORE, option bytes, and whether the H750 is in a state where debug power-up is blocked.
4. Keep using `--mode diag --tar-addr 0xffffffff` as the first smoke test; do not run SRAM benchmark until it reports `CDBGPWRUPACK`.
