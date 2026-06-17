# 2026-06-17 WDATA ACK sample delay

## Summary

The AP `DRW` linear writer failed above 45 MHz because the target ACK was sampled too early. The first ACK bit was often read as `0`, producing `last_ack=0x00`.

The `swd_write_txn` PIO program now delays each ACK low-phase sample by one extra PIO cycle while keeping request and data bits on the existing 2-cycle cadence.

This moves the stable write-only AP `DRW` linear burst ceiling from 45 MHz to 60 MHz on the STM32L452RE target.

## Change

In `pio/swd_pio.pio`, the three write-transaction ACK sample points changed from:

```text
nop side 0 [1]
```

to:

```text
nop side 0 [2]
```

This affects only ACK sampling inside the dedicated write transaction PIO. It does not slow the AP `DRW` data bit cadence.

## Validation

Build and USB auto-flash passed:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1 -Board pico2 -Uf2Family auto
powershell -NoProfile -ExecutionPolicy Bypass -File .\build_flash.ps1 -Board pico2 -Uf2Family auto
```

Write-only results after the ACK delay:

| SWD freq | Result | Timed AP DRW burst | Speed | Notes |
| --- | --- | ---: | ---: | --- |
| 45 MHz | pass | 202 us | 2436.6 KiB/s | stable after sample delay |
| 45.5 MHz | pass | 194 us | 2537.0 KiB/s | previously mostly failed |
| 46 MHz | pass | 193 us | 2550.2 KiB/s | previously failed |
| 48 MHz | pass | 186 us | 2646.2 KiB/s | pass |
| 50 MHz | pass | 175 us | 2812.5 KiB/s | pass |
| 55 MHz | pass | 164 us | 3001.1 KiB/s | pass |
| 60 MHz | pass | 159-160 us | about 3.0 MiB/s | passed twice |
| 62 MHz | fail | 46 us before failure | not meaningful | first AP DRW ACK reads `0x00` |
| 63 MHz | fail | 52 us before failure | not meaningful | same failure class |
| 65 MHz | fail | 46 us before failure | not meaningful | same failure class |
| 70 MHz | fail | 48 us before failure | not meaningful | same failure class |

Representative 60 MHz pass:

```text
60 MHz mode=write: ok=1 words=126 write=159 us 3095.5 KiB/s read=0 us 0.0 KiB/s
verify_err=0 xfer_err=0 ack_ok=127 wait=1 proto=0 last_ack=0x01 ap_ack=0x01
```

Representative 62 MHz failure:

```text
62 MHz mode=write: ok=0 words=126 write=46 us 10699.7 KiB/s read=0 us 0.0 KiB/s
xfer_err=1 ack_ok=0 proto=1 last_ack=0x00 last_data=0xa5a50000 ap_ack=0x00
```

Legacy read-write mode still passes at 20 MHz:

```text
20 MHz mode=rw: ok=1 words=126 write=468 us 1051.7 KiB/s read=2787 us 176.6 KiB/s
verify_err=0 xfer_err=0
```

## Interpretation

The write PIO can now exceed the user's 50 MHz target for AP `DRW` linear writes. The stable tested point is 60 MHz with a 126-word SRAM burst and slow setup/flush outside the timed section.

The next write limit appears again as ACK timing or signal integrity at the first AP `DRW` transfer. A further ACK delay may help, but it will add more non-data overhead per transfer. Before increasing delay again, capture 60 MHz pass and 62 MHz fail to see the target drive timing.

Read performance remains the main blocker for the full LA/programmer path.

## Next Plan

1. Capture 60 MHz pass and 62 MHz fail AP `DRW` ACK windows.
2. Decide whether another ACK delay is worth the overhead.
3. Return to read-only path: 20 MHz currently passes and 22 MHz fails.
4. Move read setup out of the timed fast path where possible, then tune read ACK/data sampling separately.
