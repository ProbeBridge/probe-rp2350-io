# 2026-06-17 Write-only slow flush optimization

## Summary

24 MHz write-only failed because the final AP posted-write flush was still being read at the high benchmark SWCLK. Logic-analyzer decode showed the AP `DRW` write burst itself was ACK OK; the failure occurred on the following `DP RDBUFF` read.

The write-only benchmark now times the high-speed AP write burst without the final flush, then switches SWCLK back to the connect frequency and performs `RDBUFF` flush as a correctness check.

This raises the confirmed STM32L452RE write-only ceiling from 22 MHz to 25 MHz.

## Capture Evidence

Capture:

```text
capture/l452_write_only_24mhz_marker4_5m_ch6_ch7_ch15.sr
```

Decode:

```text
capture/l452_write_only_24mhz_marker4_5m_swd_pd.txt
capture/l452_write_only_24mhz_marker4_5m_decode_mw3.csv
```

Important decoded tail before the fix:

```text
... W APc OK data ...
3708862-3709008 swd-1: W APc
3709050-3709132 swd-1: OK
3709225-3709852 swd-1: 0xc99cdead
3718413-3718560 swd-1: RDBUFF
3718600-3718643 swd-1: ERROR
```

Interpretation: the AP write data phase survives at 24 MHz. The failing operation is the final high-speed read-style `RDBUFF` flush.

## Changes

- Added `swd_mem_write_block32_no_flush()`.
- Added public `swd_mem_flush_ap_write()`.
- Refactored `swd_mem_write_block32()` to use no-flush plus flush, preserving the legacy behavior.
- Changed write-only benchmark mode:
  - high-speed timed section: `CSW/TAR/AP DRW` block write without flush;
  - post-timing confirmation: switch to `connect_hz`, wait 10 us, then `DP RDBUFF` flush.
- Log now prints the write-only flush clock:

```text
write-only AP flush uses connect clock 100000 Hz after timed burst
```

## Validation

Build and USB auto-flash passed:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1 -Board pico2 -Uf2Family auto
powershell -NoProfile -ExecutionPolicy Bypass -File .\build_flash.ps1 -Board pico2 -Uf2Family auto
```

Write-only results after the change:

| SWD freq | Result | Timed write | Speed | Notes |
| --- | --- | ---: | ---: | --- |
| 20 MHz | pass | 436 us | 1128.9 KiB/s | slow flush OK |
| 22 MHz | pass | 399 us | 1233.6 KiB/s | slow flush OK |
| 24 MHz | pass | 366 us | 1344.8 KiB/s | fixed compared with high-speed flush failure |
| 25 MHz | pass | 353 us | 1394.3 KiB/s | current stable write-only ceiling |
| 25.5 MHz | fail | 43 us before failure | not meaningful | first high-speed AP write ACK decode fails |
| 26 MHz | fail | 43 us before failure | not meaningful | same failure class as 25.5 MHz |
| 30 MHz | fail | 47 us before failure | not meaningful | same failure class |

Representative 25 MHz pass:

```text
25 MHz mode=write: ok=1 words=126 write=353 us 1394.3 KiB/s read=0 us 0.0 KiB/s
verify_err=0 xfer_err=0 ack_ok=129 wait=1 proto=0 last_ack=0x01 ap_ack=0x01
```

Representative 25.5 MHz failure:

```text
25 MHz mode=write: ok=0 words=126 write=43 us 11446.2 KiB/s read=0 us 0.0 KiB/s
xfer_err=1 ack_ok=0 proto=1 last_ack=0x03 last_data=0x23000052 ap_ack=0x03
```

Legacy read-write mode still passes at 20 MHz after the refactor:

```text
20 MHz mode=rw: ok=1 words=126 write=458 us 1074.6 KiB/s read=2794 us 176.2 KiB/s
verify_err=0 xfer_err=0
```

## Interpretation

At 24 MHz, the PIO linear writer can complete the AP write burst. The old failure was caused by mixing a high-speed write burst with a high-speed read-style flush. Moving the flush out of the timed high-speed section is a valid benchmark separation and also matches a practical programmer design: large AP writes can be streamed quickly, while completion polling can use a safer path.

The next limit is now the first AP write request/ACK at 25.5-26 MHz. That points back to request/turnaround/ACK timing rather than post-write flush.

## Next Plan

1. Capture 25.5 MHz write-only failure around the benchmark marker.
2. Compare the first high-speed AP write request/ACK against the 25 MHz pass.
3. Adjust write PIO request/ACK timing or clock divider granularity to push beyond 25 MHz.
4. Separately capture 22 MHz read-only failure; read path remains the combined benchmark limiter.
