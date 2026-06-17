# H750 SWD sweep after NRST Hi-Z fix

Date: 2026-06-17

## Context

After fixing STM32H750 NRST release to Hi-Z and changing DP power-up to the
hbprobe/OpenOCD-style sequence, reset-halt and MEM-AP attach are stable again.
This run measures the separated SRAM benchmark paths:

- write-only: dedicated PIO linear writer
- read-only: dedicated PIO read fast path

Common run parameters:

- Target: STM32H750VBT6
- Target clock init: HSI64 -> PLL1 480 MHz
- Connect/init SWD clock: 100 kHz
- Benchmark SRAM base: 0x24001000
- Benchmark words: 126
- SWDIO: IO21
- SWCLK: IO22
- NRST: IO27 released Hi-Z, IO26 pulls high through 1 kOhm

## Write-only sweep

| Requested SWD | Result | Write time | Throughput | Notes |
|---:|:---:|---:|---:|---|
| 8 MHz | pass | 879 us | 559.9 KiB/s | ack_ok=127 |
| 12 MHz | pass | 598 us | 823.1 KiB/s | ack_ok=127 |
| 16 MHz | pass | 459 us | 1072.3 KiB/s | ack_ok=127 |
| 20 MHz | pass | 376 us | 1309.0 KiB/s | ack_ok=127 |
| 24 MHz | pass | 316 us | 1557.6 KiB/s | ack_ok=127 |
| 30 MHz | pass | 266 us | 1850.3 KiB/s | ack_ok=127 |
| 40 MHz | pass | 206 us | 2389.3 KiB/s | ack_ok=127 |
| 45 MHz | pass | 193 us | 2550.2 KiB/s | ack_ok=127 |
| 50 MHz | pass | 174 us | 2828.7 KiB/s | ack_ok=127 |
| 60 MHz | pass | 150 us | 3281.2 KiB/s | ack_ok=127 |
| 70 MHz | fail | 48 us | invalid | ack_ok=0, proto=1, last_ack=0x00 |
| 75 MHz | pass | 128 us | 3845.2 KiB/s | ack_ok=127 |

Observation: 70 MHz failing while 75 MHz passes is consistent with PIO divider
quantization. The write-data PIO program is 2 cycles/bit, so at 150 MHz system
clock the divider=1 limit produces exactly 75 MHz. Some fractional divider
settings can have worse edge placement than the integer divider=1 case.

## Read-only sweep

| Requested SWD | Result | Read time | Throughput | Notes |
|---:|:---:|---:|---:|---|
| 8 MHz | pass | 850 us | 579.0 KiB/s | ack_ok=127 |
| 12 MHz | pass | 590 us | 834.2 KiB/s | ack_ok=127 |
| 16 MHz | pass | 469 us | 1049.4 KiB/s | ack_ok=127 |
| 20 MHz | pass | 407 us | 1209.3 KiB/s | ack_ok=127 |
| 24 MHz | pass | 353 us | 1394.3 KiB/s | ack_ok=127 |
| 26 MHz | pass | 347 us | 1418.4 KiB/s | ack_ok=127 |
| 27 MHz | fail | 402 us | invalid | proto=1, parity=1, last_ack=0x07 |
| 28 MHz | fail | 383 us | invalid | ack_ok=126, proto=2, last_ack=0x07 |
| 29 MHz | fail | 392 us | invalid | ack_ok=126, proto=2, last_ack=0x07 |
| 30 MHz | fail | 381 us | invalid | ack_ok=126, proto=2, last_ack=0x07 |
| 40 MHz | fail | 382 us | invalid | ack_ok=126, proto=2, last_ack=0x07 |

Observation: the read transaction PIO program is currently modeled as
6 cycles/bit. With clk_sys=150 MHz, divider=1 corresponds to a structural upper
limit of 25 MHz before the requested clock exceeds what this PIO loop can
produce cleanly. The 26 MHz pass is near the edge; 27 MHz and above fail with
fast-path protocol/parity errors instead of WAIT.

## Current conclusion

The H750 target and DP/MEM-AP initialization are no longer the limiting factor.
The current limits are now path-specific:

- write burst: stable at the 75 MHz integer-divider PIO limit in this test
- read burst: stable to about 26 MHz, limited by the 6-cycle read PIO loop

## Next plan

1. Capture 27 MHz read failure with CH6/CH7/CH15 to confirm whether the first
   bad bit is ACK sampling, data sampling, or turnaround.
2. Inspect and reduce the read PIO fast path cycle count. The target is to
   move from the current 6-cycle read transfer timing toward a 4-cycle or
   lower steady-state read loop.
3. Add firmware reporting of actual PIO divider/effective clock per path, so
   sweep logs show requested frequency and real generated frequency.
4. Re-run read sweep after the PIO reader optimization, then compare against
   write-only and hbprobe 10 MHz baseline captures.

