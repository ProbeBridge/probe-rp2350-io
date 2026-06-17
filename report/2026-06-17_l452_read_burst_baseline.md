# 2026-06-17 STM32L452 SRAM read-burst baseline

## Summary

After the MEM-AP power-up fix, STM32L452RE reset-halt, MEM-AP access, SRAM R/W, and HSI16+PLL 80 MHz initialization are stable. This report records the first stable SRAM benchmark baseline.

The write burst path is usable at several MHz. The read path is currently conservative: AP read fast chunk is limited to 1 transfer and every block read flushes posted CSW/TAR writes before starting PIO read transactions.

## Changes

- Added a shared `swd_power_up_debug()` helper for the STM32-compatible DAP power-up condition.
- Added `swd_recover_debug_port()` for read WAIT/error recovery attempts.
- Added DP RDBUFF flush after setting AP `CSW/TAR` before block reads, because immediate no-gap AP read can observe WAIT while posted AP writes are still pending.
- Limited `SWD_READ_AP_FAST_CHUNK_MAX` to `1` for a stable real-target baseline.
- Added a 2 us gap before reading DP RDBUFF after a PIO read transaction.

## Results

All tests used:

```powershell
python .\tools\run_swd_single_hid.py --swd-freq <freq> --connect-freq 100kHz --timeout 35
```

The target was reset-halted and clocked to 80 MHz in each run.

| SWD freq | Result | Write speed | Read speed | Notes |
| --- | --- | ---: | ---: | --- |
| 100 kHz | pass | 7.3 KiB/s | 6.5 KiB/s | `capture/swd_l452_read_chunk4_flush_100khz.log` |
| 1 MHz | pass | 71.8 KiB/s | 29.8 KiB/s | `capture/swd_l452_read_chunk1_1mhz.log` |
| 2 MHz | pass | 141.6 KiB/s | 47.4 KiB/s | `capture/swd_l452_read_chunk1_2mhz.log` |
| 4 MHz | pass | 274.2 KiB/s | 67.1 KiB/s | `capture/swd_l452_read_chunk1_4mhz.log` |
| 6 MHz | pass | 396.9 KiB/s | 77.3 KiB/s | `capture/swd_l452_read_chunk1_6mhz.log` |
| 7 MHz | pass | 458.3 KiB/s | 80.8 KiB/s | `capture/swd_l452_read_chunk1_7mhz.log` |
| 7.5 MHz | pass | 484.9 KiB/s | 82.7 KiB/s | `capture/swd_l452_read_chunk1_7p5mhz.log` |
| 8 MHz | fail | 509.5 KiB/s | 218.0 KiB/s before failure | fails at read index 44, `last_ack=0x07` |

Representative 7.5 MHz pass:

```text
7 MHz: ok=1 words=126 write=1015 us 484.9 KiB/s read=5948 us 82.7 KiB/s
verify_err=0 xfer_err=0 ack_ok=384 wait=2 fault=0 proto=0 parity=0
```

Representative 8 MHz failure:

```text
8 MHz: ok=0 words=126 write=966 us 509.5 KiB/s read=2258 us 218.0 KiB/s
rd_phase=7 rd_i=44 rd_ch=1 rd_x=1 ap_ack=0x01 last_ack=0x07
```

## Interpretation

The write path is the current performance leader and scales with SWD frequency. The read path is stable up to 7.5 MHz only with chunk size 1, so its throughput is dominated by per-word RDBUFF/CPU overhead rather than SWCLK.

The earlier chunk sizes 4 and 126 fail because PIO no-gap AP read transactions eventually hit WAIT/RDBUFF recovery issues. The required AP posted-write flush before block read is confirmed: without it, even 100 kHz can fail on the first read chunk.

## Next Plan

1. Capture the 8 MHz read failure around index 44 with `CH6=SWCLK`, `CH7=SWDIO`, and `CH15=marker`.
2. Decode the failing read transaction and distinguish true target WAIT from PIO turnaround/sample timing error.
3. Optimize read PIO in small steps: first chunk 2, then 4, then no-gap burst once ACK/RDBUFF recovery is reliable.
4. Split benchmark output into explicit write-only and read-only modes so write-burst tuning is not blocked by read-burst experiments.
