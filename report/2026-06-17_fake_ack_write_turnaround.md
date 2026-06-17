# 2026-06-17 PIO fake ACK write-turnaround verification

## Summary

This step verifies the host-side SWD write path with the STM32 target disconnected:

- `IO21`: host SWDIO
- `IO20`: fake target SWDIO, connected to `IO21` through 1 kOhm
- `IO22`: SWCLK
- `IO16` / `CH15`: debug marker

The previous core1 bit-banged fake target was not reliable enough for this job. At 100 kHz it could count the request edges, but ACK timing was still marginal; at 1 MHz it missed the fast edge sequence and timed out. The replacement is a PIO fake target that waits for 9 SWCLK falling edges, drives ACK `001`, then releases the line after ACK2.

## Implementation

Added HID command `0x22` and script:

```powershell
python .\tools\run_swd_fake_ack_write_hid.py --swd-freq 1MHz --repeat 1
```

The fake target PIO program is loaded temporarily into PIO2 for the selftest. Because PIO2 normally holds the read-burst transaction program, the selftest restores `swd_read_txn` after completion so later real-target read benchmarks can still run.

For each transfer the firmware runs:

```text
host PIO0: request + turnaround + ACK sample
fake PIO2: count 8 request falling edges + 1 turnaround falling edge
fake PIO2: drive ACK0 high, ACK1 low, ACK2 low
host PIO0: if ACK OK, emit write turnaround + 32-bit WDATA + parity
```

The write data pattern is fixed at `0xa5a55a5a`; expected parity is `0`.

## Verification

Build:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1 -Board pico2 -Uf2Family auto
```

Flash and 1 MHz selftest:

```powershell
python .\tools\run_swd_fake_ack_write_hid.py --flash --debug-marker --swd-freq 1MHz --repeat 1 --timeout 10 --output capture/swd_fake_ack_write_1mhz_piofake_repeat1.log
```

Result:

```text
fake ACK write selftest done last_ack=0x01 parity=0 fake_status=0x4f4b0009 result=ack-ok
```

LA capture:

```text
capture/fake_ack_write_piofake_1mhz_repeat1_ch6_ch7_ch15.sr
```

Decoded at stable points after SWCLK falling edges:

```text
request=[1,0,0,0,0,0,0,1]
turnaround+ack=[1,1,0,0]
ack=0x01
write_turnaround=1
data32=0xa5a55a5a
parity=0
```

The first 8 request clocks are 1 MHz. The expected 1-cycle turnaround appears before ACK, then the host emits the write-turnaround clock before WDATA. The captured WDATA matches the firmware pattern.

8 MHz repeat check:

```powershell
python .\tools\run_swd_fake_ack_write_hid.py --swd-freq 8MHz --repeat 8 --timeout 10 --output capture/swd_fake_ack_write_piofake_8mhz_repeat8.log
```

Result:

```text
fake ACK write selftest done last_ack=0x01 parity=0 fake_status=0x4f4b0009 result=ack-ok
```

## Conclusion

The host request/turnaround/ACK sampling path and the write-turnaround/WDATA/parity path are now verified independently of the STM32 target. The core1 fake target approach should not be used for high-speed timing validation; PIO-side fake target logic is precise enough for this class of test.

## Next Plan

The next step returns to the final target: reconnect STM32L452RE on `IO21` SWDIO, `IO22` SWCLK, and `IO27` NRST, then run real-target SWD at conservative speed first:

1. Validate `line reset -> JTAG-to-SWD -> DP IDCODE -> ABORT -> CTRL/STAT`.
2. Fix any remaining connect/reset-halt issues using LA decode against the known-good turnaround timing.
3. Initialize STM32L452 internal clock and PLL to 80 MHz.
4. Re-run SRAM write burst and read burst benchmarks at increasing SWD frequencies.
