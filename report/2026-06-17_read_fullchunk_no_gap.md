# RP2350 SWD read fullchunk no-gap benchmark

Date: 2026-06-17

## Change

- Changed AP read block scheduling from `SWD_READ_AP_FAST_CHUNK_MAX = 1` to `SWD_READ_AP_FAST_CHUNK_MAX = SWD_READ_AP_BURST_MAX`.
- Removed the fixed 2 us delay before the final DP RDBUFF read by making `SWD_READ_AP_RDBUFF_SETTLE_US = 0`.
- Kept the existing MEM-AP posted-read alignment:
  - Continuous AP DRW read transfers are captured in one PIO/DMA run.
  - Returned AP data are shifted down by one word.
  - One final DP RDBUFF read supplies the last word.
- Updated benchmark output to print exact Hz plus MHz, so fractional frequencies such as 20.5 MHz are not truncated.

## Verification

Firmware was rebuilt and USB-flashed with:

```powershell
.\build_flash.ps1 -Board pico2 -Uf2Family auto
```

12 MHz read-only final validation:

```text
12000000 Hz (12.000 MHz) mode=read: ok=1 words=126 write=7039 us 69.9 KiB/s read=603 us 816.2 KiB/s verify_err=0 xfer_err=0 ack_ok=127 wait=0 fault=0 proto=0 parity=0 rd_ch=126 rd_x=126
```

20 MHz read-only final validation:

```text
20000000 Hz (20.000 MHz) mode=read: ok=1 words=126 write=7030 us 70.0 KiB/s read=389 us 1265.3 KiB/s verify_err=0 xfer_err=0 ack_ok=127 wait=0 fault=0 proto=0 parity=0 rd_ch=126 rd_x=126
```

20.5 MHz read-only boundary check:

```text
20500000 Hz (20.500 MHz) mode=read: ok=0 words=126 read=361 us xfer_err=1 ack_ok=18 parity=1 rd_phase=6 rd_i=16 rd_ch=126 rd_x=16
```

## Logic Analyzer Check

Captured CH6=SWCLK, CH7=SWDIO, CH15=IO16 marker at 500 MHz:

```text
capture/l452_read_fullchunk_12mhz_ch6_ch7_ch15.sr
```

Edge statistics around the high-speed marker:

```text
run rises=5796
duration=477.43 us
median rising-edge gap=82 ns
max rising-edge gap=102 ns
gaps > 1 us = 0
```

This confirms the measured 12 MHz read section is a continuous SWCLK burst, not the previous chunk=1 CPU-driven loop with 6-8 us gaps between returned words.

## Frequency Sweep

Read-only mode, connect clock 1 MHz, 126 words:

| SWD frequency | Result | Read time | Throughput | Notes |
| --- | --- | ---: | ---: | --- |
| 8 MHz | pass | 819 us | 601.0 KiB/s | `rd_ch=126` |
| 12 MHz | pass | 572-603 us | 816-860 KiB/s | no-gap capture taken at 12 MHz |
| 16 MHz | pass | 456 us | 1079.4 KiB/s | `rd_ch=126` |
| 18 MHz | pass | 415 us | 1186.0 KiB/s | `rd_ch=126` |
| 20 MHz | pass | 380-389 us | 1265-1295 KiB/s | current stable top point |
| 20.5 MHz | fail | 361 us before abort | 1363.4 KiB/s before abort | parity error around transfer 16 |
| 21 MHz | fail | 344 us before abort | 1430.8 KiB/s before abort | parity error around transfer 4 |
| 22 MHz | fail | 335 us before abort | 1469.2 KiB/s before abort | parity error around transfer 2 |
| 24 MHz | fail | 347 us before abort | 1418.4 KiB/s before abort | protocol/parity error |
| 26 MHz | fail | 337 us before abort | 1460.5 KiB/s before abort | protocol/parity error |

## Conclusion

The original 6-8 us gaps were caused by `SWD_READ_AP_FAST_CHUNK_MAX = 1` plus the per-word DP RDBUFF read and fixed 2 us delay. Fullchunk read now issues the complete 126-word AP DRW read phase as one PIO/DMA burst and uses one final DP RDBUFF read for posted-read completion.

Current stable fullchunk read limit on the STM32L452RE setup is 20 MHz. The next bottleneck is read data sampling margin above 20 MHz, visible as early parity/protocol errors rather than WAIT ACKs.

## Next Plan

1. Tune `swd_read_txn` data/parity sample point for 20.5-22 MHz, likely by moving the data sample deeper into SWCLK high phase or splitting request/ACK timing from data timing.
2. Capture 20.5 MHz failure with CH6/CH7/CH15 and locate the exact bit where parity first diverges.
3. Add a read fast-path fallback policy: fullchunk burst for stable frequencies, smaller chunk or slower retry only after ACK/parity failure.
