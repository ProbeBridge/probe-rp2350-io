# 2026-06-16 SWD read burst ACK fast path report

## Summary

This task split the SWD burst paths by PIO block:

- `PIO1` remains the dedicated linear write burst engine.
- `PIO2` is now a dedicated read burst engine for ACK-OK fast path.
- Single read transfers were moved back to the slower `PIO0` request/ack + data path so normal init/reset/debug reads do not depend on the burst reader.
- MEM-AP block read now uses PIO2 AP-DRW posted-read burst, then reads final `DP_RDBUFF` through the slow DP read path.

The PIO2 reader samples ACK in PIO. On ACK OK it samples 32-bit data and parity, pushes `{data, status}`, and immediately enters the next read transfer. On non-OK ACK it pushes status, raises PIO2 IRQ1, and stops for CPU fallback.

## Important Fixes

- Added DMA support for PIO2 read burst RX/TX service.
- Added PIO2 error IRQ handling so CPU can abort the burst immediately instead of waiting for timeout.
- Added `set pindirs, 1` at the start of each PIO2 read transfer, required for continuous read transfers after target-to-host turnaround.
- Cleared ISR before parity sampling with `mov isr, null`; without this, the parity status word could contain shifted data residue.
- Changed PIO2 read timing to 6 PIO cycles per SWCLK bit for stable 20 MHz operation.

## Bench Results

Target: STM32L452RE, HSI16 + PLL initialized to 80 MHz.

64-word SRAM benchmark at `0x20001000`:

| SWD freq | Result | Write | Read | Notes |
| --- | --- | ---: | ---: | --- |
| 8 MHz | PASS | 489 us | 639 us | `capture/swd_read_pio2_ackfast_6cycle_8mhz.log` |
| 15 MHz | PASS | 285 us | 452 us | `capture/swd_read_pio2_ackfast_6cycle_15mhz.log` |
| 18 MHz | PASS | 251 us | 415 us | `capture/swd_read_pio2_ackfast_6cycle_18mhz.log` |
| 20 MHz | PASS | 242 us | 443 us | `capture/swd_read_pio2_ackfast_6cycle_20mhz.log` |
| 21 MHz | FAIL | 226 us | 3545 us | Repeated WAIT at read start |
| 22 MHz | FAIL | 216 us | 172 us | Read parity/protocol failure around third transfer |
| 24 MHz | FAIL | 188 us | 0 us | Write phase protocol ACK `0x03` |

Current reliable upper point is 20 MHz on this wiring/target setup.

## Remaining Work

- Decode or capture 21-22 MHz failures to distinguish target WAIT from signal-integrity/sample-point limits.
- Consider a separate PIO2 read variant for 5-cycle fast mode below 18 MHz and 6-cycle stable mode at 20 MHz.
- If final throughput is still insufficient, remove the slow `DP_RDBUFF` read by creating a dedicated PIO2 DP read finalizer or batching posted-read drain differently.
