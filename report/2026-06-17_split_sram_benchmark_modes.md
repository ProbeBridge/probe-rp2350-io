# 2026-06-17 Split STM32L452 SRAM benchmark modes

## Summary

SRAM benchmark now supports three HID commands:

- `0x20`: legacy read-write benchmark.
- `0x23`: write-only SRAM burst benchmark.
- `0x24`: read-only SRAM burst benchmark.

The Python runners now accept `--mode rw|write|read`. Default remains `rw`, so existing commands keep the previous behavior.

Read-only mode first preloads the SRAM pattern at the connect clock, then switches to the requested benchmark SWD clock and times only the read burst plus verification. This separates read-burst timing from write-burst timing and prevents the combined benchmark from hiding which direction failed.

## Changes

- Added `STM32L452_SRAM_BENCH_WRITE_ONLY` and `STM32L452_SRAM_BENCH_READ_ONLY`.
- Added `stm32l452_sram_write_benchmark()`.
- Added `stm32l452_sram_read_benchmark()`, with SRAM preload at `connect_hz`.
- Added HID commands `0x23` and `0x24`.
- Added `--mode` to:
  - `tools/run_swd_single_hid.py`
  - `tools/run_swd_bench_hid.py`
- Kept normal no-debug-marker firmware as the performance test build.

## Build And Flash

Build passed:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1 -Board pico2 -Uf2Family auto
```

Flashed with the existing USB auto-flash flow:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build_flash.ps1 -Board pico2 -Uf2Family auto
```

## Validation

Commands used:

```powershell
python .\tools\run_swd_single_hid.py --mode write --swd-freq <freq> --connect-freq 100kHz --timeout 35
python .\tools\run_swd_single_hid.py --mode read  --swd-freq <freq> --connect-freq 100kHz --timeout 35
```

### Write-only Results

| SWD freq | Result | Time | Speed | Notes |
| --- | --- | ---: | ---: | --- |
| 20 MHz | pass | 453 us | 1086.5 KiB/s | retry after one pre-benchmark MEM-AP transient |
| 22 MHz | pass | 425 us | 1158.1 KiB/s | stable write-only baseline |
| 24 MHz | fail | 377 us before failure | 1305.5 KiB/s before failure | `xfer_err=1`, `last_ack=0x06` |
| 30 MHz | fail | 43 us before failure | not meaningful | first high-speed AP write sees `ap_ack=0x03` |
| 40 MHz | fail | 46 us before failure | not meaningful | same failure class as 30 MHz |
| 50 MHz | fail | 40 us before failure | not meaningful | same failure class as 30 MHz |

Representative 22 MHz write-only pass:

```text
22 MHz mode=write: ok=1 words=126 write=425 us 1158.1 KiB/s read=0 us 0.0 KiB/s
verify_err=0 xfer_err=0 ack_ok=129 wait=1 proto=0 last_ack=0x01 ap_ack=0x01
```

### Read-only Results

| SWD freq | Result | Preload time | Read time | Read speed | Notes |
| --- | --- | ---: | ---: | ---: | --- |
| 20 MHz | pass | 67365 us | 2804 us | 175.5 KiB/s | preloaded at 100 kHz |
| 22 MHz | fail | 67357 us | 199 us before failure | not meaningful | read hits WAIT/protocol immediately |
| 24 MHz | fail | 67355 us | 44 us before failure | not meaningful | setup/first read ACK decode invalid |

Representative 20 MHz read-only pass:

```text
20 MHz mode=read: ok=1 words=126 write=67365 us 7.3 KiB/s read=2804 us 175.5 KiB/s
verify_err=0 xfer_err=0 ack_ok=255 wait=1 proto=0 rd_i=126 ap_ack=0x01
```

Representative 22 MHz read-only failure:

```text
22 MHz mode=read: ok=0 words=126 write=67357 us 7.3 KiB/s read=199 us 2473.3 KiB/s
xfer_err=1 ack_ok=3 wait=2 proto=1 last_ack=0x07 rd_phase=2 rd_i=0 rd_wait=1 ap_ack=0x02
```

## Interpretation

The split confirms that the current combined-benchmark ceiling is dominated by the read path. Write-only is clean through 22 MHz and fails at 24 MHz later than the read path. Read-only passes at 20 MHz, but already fails at 22 MHz on the first read burst.

The 24 MHz write-only failure is useful because it is not masked by read verification. It should be captured around the benchmark marker to see whether the final ACK/data phase is marginal or whether the write block completion/idle sequence is producing a protocol decode error.

One write-only run immediately after flashing failed before the benchmark after `MEM-AP ready ap_idr=0x00000000`; retry passed. This is a separate connect/recovery robustness issue and should not be treated as the write-only burst result.

## Next Plan

1. Capture 24 MHz write-only around the benchmark marker with `CH6=SWCLK`, `CH7=SWDIO`, `CH15=marker`.
2. Decode whether the 24 MHz write-only `last_ack=0x06` is target timing, PIO turnaround timing, or post-write idle/flush handling.
3. Capture 22 MHz read-only failure and compare ACK sampling against the 20 MHz pass.
4. Tune the write PIO and read PIO separately, starting with ACK sample point and post-transfer idle handling.
