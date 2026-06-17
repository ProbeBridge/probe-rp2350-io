# 2026-06-17 STM32L452 no-debug frequency sweep

## Summary

The previous 8 MHz read failure was not a stable target limit. Reflashing the normal firmware without the global `SWD_DEBUG_MARKER` instrumentation makes the STM32L452RE SRAM benchmark pass from 8 MHz through 20 MHz.

The current stable baseline is therefore:

- 20 MHz SWD benchmark clock passes full SRAM write/read/verify.
- Write burst reaches about 1079 KiB/s at 20 MHz.
- Read path is still conservative and reaches about 112 KiB/s at 20 MHz because AP read chunking is limited to 1 transfer.
- 22 MHz write burst still completes, but read fails immediately after the first few reads with WAIT/protocol status.
- 24 MHz and above are not stable for the combined benchmark with the current request/turnaround/ACK/data timing.

## Test Setup

Firmware was built and flashed without `--debug-marker`:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build_flash.ps1 -Board pico2 -Uf2Family auto
```

All benchmark runs used:

```powershell
python .\tools\run_swd_single_hid.py --swd-freq <freq> --connect-freq 100kHz --timeout 35
```

The target was STM32L452RE. The probe performs reset-halt and initializes the target internal HSI16+PLL clock to 80 MHz before the SRAM benchmark.

## Results

| SWD freq | Result | Write speed | Read speed | Notes |
| --- | --- | ---: | ---: | --- |
| 8 MHz | pass | 502.2 KiB/s | 92.1 KiB/s | `capture/swd_l452_read_chunk1_8mhz_benchmark_marker_capture.log` |
| 10 MHz | pass | 616.0 KiB/s | 98.4 KiB/s | `capture/swd_l452_nodebug_chunk1_10mhz.log` |
| 12 MHz | pass | 725.9 KiB/s | 102.5 KiB/s | `capture/swd_l452_nodebug_chunk1_12mhz.log` |
| 15 MHz | pass | 863.5 KiB/s | 105.5 KiB/s | `capture/swd_l452_nodebug_chunk1_15mhz.log` |
| 18 MHz | pass | 1000.4 KiB/s | 109.8 KiB/s | `capture/swd_l452_nodebug_chunk1_18mhz.log` |
| 20 MHz | pass | 1079.4 KiB/s | 111.6 KiB/s | `capture/swd_l452_nodebug_chunk1_20mhz.log` |
| 22 MHz | fail | 1152.7 KiB/s before read failure | 1674.1 KiB/s before failure | read fails at `rd_i=2`, `wait=3`, `last_ack=0x07` |
| 24 MHz | fail | 1227.4 KiB/s before read failure | not meaningful | early read/setup failure, `last_ack=0x03` |
| 30 MHz | fail | not meaningful | not run | first high-speed AP write sees invalid ACK/protocol error |
| 40 MHz | fail | not meaningful | not run | same failure class as 30 MHz |
| 50 MHz | fail | not meaningful | not run | same failure class as 30 MHz |

Representative 20 MHz pass:

```text
20 MHz: ok=1 words=126 write=456 us 1079.4 KiB/s read=4411 us 111.6 KiB/s
verify_err=0 xfer_err=0
```

Representative 22 MHz failure:

```text
22 MHz: ok=0 words=126 write=427 us 1152.7 KiB/s read=294 us 1674.1 KiB/s
verify_err=0 xfer_err=1 ack_ok=136 wait=3 fault=0 proto=1 parity=0
last_ack=0x07 rd_phase=2 rd_i=2 rd_ch=1 rd_x=0 rd_wait=1 ap_ack=0x02
```

Representative 30 MHz failure:

```text
30 MHz: ok=0 words=126 write=32 us 15380.9 KiB/s read=0 us 0.0 KiB/s
verify_err=0 xfer_err=1 ack_ok=0 wait=0 fault=0 proto=1 parity=0
last_ack=0x03 last_data=0x23000052 ap_ack=0x03
```

## Interpretation

The global `SWD_DEBUG_MARKER` build perturbs the benchmark enough to create a false 8 MHz failure. Performance numbers should use the normal firmware. `CH15` should remain limited to explicit benchmark marker pulses unless a dedicated timing diagnostic is being run.

The write path scales well through 22 MHz on the real target. The combined benchmark fails at 22 MHz because the read path hits WAIT/protocol status very early. At 30 MHz and above, even the first high-speed AP write in the benchmark is no longer reliable with the current PIO timing.

The 8 MHz capture file named `capture/l452_8mhz_read_fail_benchmark_marker_ch6_ch7_ch15.sr` actually corresponds to a passing no-debug run and can still be used to inspect the benchmark-start SWCLK waveform.

## Next Plan

1. Add explicit write-only and read-only SRAM benchmark commands so write burst can be tuned above 22 MHz without the read path masking the result.
2. Capture benchmark windows at 20 MHz, 22 MHz, and 24 MHz with normal firmware to verify the actual SWCLK period and turnaround timing.
3. Tune write PIO and read PIO separately. Keep read burst on the ACK OK fast path first; use CPU fallback only for non-OK ACK/parity.
4. Avoid global debug marker builds for performance runs; add narrow, command-specific markers only when a waveform needs phase correlation.
