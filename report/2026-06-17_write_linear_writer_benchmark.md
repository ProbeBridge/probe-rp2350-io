# 2026-06-17 Pure AP DRW linear writer benchmark

## Summary

The previous 25.5 MHz write-only failure was not the linear writer limit. It failed during high-speed `AP_CSW` setup before the AP `DRW` burst started.

Write-only mode now performs:

1. `CSW/TAR` setup at `connect_hz`.
2. Timed high-speed AP `DRW` linear burst only.
3. `DP RDBUFF` flush at `connect_hz`.

This matches the intended dedicated linear writer benchmark. On STM32L452RE, the current stable AP `DRW` linear write limit is 45 MHz.

## Changes

- Added `swd_mem_write_block32_setup()`.
- Added `swd_mem_write_block32_data_no_flush()`.
- Refactored `swd_mem_write_block32_no_flush()` to call setup plus data burst.
- Changed write-only benchmark to keep setup and flush outside the timed high-speed section.
- Updated log text:

```text
write-only CSW/TAR setup and AP flush use connect clock 100000 Hz outside timed burst
```

## Why This Was Needed

At 25.5 MHz, the failed high-speed operation was `AP_CSW = 0x23000052`, not the AP `DRW` data burst:

```text
last_ack=0x03 last_data=0x23000052 ap_ack=0x03
```

That measured the generic setup path rather than the dedicated linear writer. Moving setup out of the timed path makes the benchmark measure the PIO writer that repeatedly issues AP `DRW` writes.

## Results

All runs used:

```powershell
python .\tools\run_swd_single_hid.py --mode write --swd-freq <freq> --connect-freq 100kHz --timeout 35
```

| SWD freq | Result | Timed AP DRW burst | Speed | Notes |
| --- | --- | ---: | ---: | --- |
| 25 MHz | pass | 312 us | 1577.5 KiB/s | pure linear writer |
| 25.5 MHz | pass | 303 us | 1624.4 KiB/s | setup no longer limits |
| 26 MHz | pass | 292 us | 1685.6 KiB/s | pure linear writer |
| 28 MHz | pass | 272 us | 1809.5 KiB/s | pure linear writer |
| 30 MHz | pass | 260 us | 1893.0 KiB/s | pure linear writer |
| 35 MHz | pass | 228 us | 2158.7 KiB/s | pure linear writer |
| 40 MHz | pass | 206 us | 2389.3 KiB/s | pure linear writer |
| 45 MHz | pass | 187 us | 2632.0 KiB/s | current stable ceiling |
| 45.5 MHz | fail | 57 us before failure | not meaningful | first AP DRW ACK reads `0x00` |
| 46 MHz | fail | 58 us before failure | not meaningful | same failure class |
| 47 MHz | fail | 44 us before failure | not meaningful | same failure class |
| 48 MHz | fail | 44 us before failure | not meaningful | same failure class |
| 49 MHz | fail | 46 us before failure | not meaningful | same failure class |
| 50 MHz | fail | 47 us before failure | not meaningful | same failure class |

Representative 45 MHz pass:

```text
45 MHz mode=write: ok=1 words=126 write=187 us 2632.0 KiB/s read=0 us 0.0 KiB/s
verify_err=0 xfer_err=0 ack_ok=127 wait=1 proto=0 last_ack=0x01 ap_ack=0x01
```

Representative 45.5 MHz failure:

```text
45 MHz mode=write: ok=0 words=126 write=57 us 8634.9 KiB/s read=0 us 0.0 KiB/s
xfer_err=1 ack_ok=0 proto=1 last_ack=0x00 last_data=0xa5a50000 ap_ack=0x00
```

Legacy read-write mode still passes after the refactor:

```text
20 MHz mode=rw: ok=1 words=126 write=457 us 1077.0 KiB/s read=2785 us 176.7 KiB/s
verify_err=0 xfer_err=0
```

## Interpretation

The dedicated PIO linear writer is now validated to 45 MHz on the STM32L452RE target with HSI16+PLL at 80 MHz. The failure above 45 MHz happens on the first AP `DRW` write ACK and returns `0x00`, so the next tuning target is the PIO writer ACK turnaround/sample timing and signal integrity at the target.

The combined benchmark remains limited by read burst behavior, not by write throughput.

## Next Plan

1. Capture 45 MHz pass and 45.5 MHz fail around the AP `DRW` ACK window.
2. Adjust `swd_write_txn` ACK sampling point while keeping data bits at the high-speed 2-cycle cadence.
3. Re-test 45.5/46/48/50 MHz write-only after the ACK timing change.
4. Return to read-only: 20 MHz passes, 22 MHz fails; read path still needs ACK/data fast-path tuning.
