# H750 Read Burst 5-Cycle PIO And RDBUFF Fix

## Context

- Target: STM32H750VBT6, HSI64 -> PLL1 480 MHz.
- Probe pins: SWDIO IO21, SWCLK IO22, CH15 marker IO16.
- Build flashed: `.\build_flash.ps1 -Board pico2 -DebugMarker -Read5Cyc`.
- Test command family:
  `python .\tools\run_swd_single_hid.py --target h750 --mode read --swd-freq <freq> --connect-freq 8MHz --timeout 45`

## LA Decode Finding

The 27 MHz failure was captured on CH6/CH7/CH15:

- Capture: `capture/h750_read5_27mhz_connect8m_ch6_ch7_ch15_20260617_162717.sr`
- Initial sigrok decoder output appeared to show an ACK ERROR inside the AP DRW read stream.
- Re-decoding at the PIO-equivalent sampling point, falling edge + about 8 LA samples at 500 MHz, showed all 126 AP DRW read transfers ACK OK with valid parity.
- The real failing transaction was the final `DP_RDBUFF` read after the AP read burst. It used the old ordinary DP read path, not the 5-cycle burst read path.

One tooling bug was also fixed: `tools/decode_swd_filtered.py` sorted `.sr` chunks lexicographically, so `logic-1-10` could be read before `logic-1-2`. It now sorts chunks numerically.

## Firmware Changes

- Added optional `SWD_READ_TXN_5CYC` build switch.
- Added `swd_read_txn_5cyc` PIO program for AP/DP read transactions.
- Clock logging now prints actual per-path cycle counts and effective frequencies.
- Benchmark logs now include the first verify mismatch index/value.
- `swd_memap.c` now reads the final `DP_RDBUFF` after an AP read burst through `swd_read_dp_reg_burst(..., count=1)`, so the final read uses the same 5-cycle PIO sampling path as the AP DRW burst.

## Verification

After the RDBUFF fix:

| Requested | Effective rtxn | Result |
|---|---:|---|
| 27 MHz | 27.042 MHz | PASS |
| 28 MHz | 28.029 MHz | PASS |
| 29 MHz | 28.981 MHz | PASS |
| 30 MHz | 30.000 MHz | PASS |
| 40 MHz | 30.000 MHz | PASS, clamped by `div=1.000` |

Representative 30 MHz result:

`ok=1 words=126 read=301 us verify_err=0 xfer_err=0 ack_ok=127 wait=0 fault=0 proto=0 parity=0`

## Current Limit

With RP2350 `clk_sys=150 MHz` and a 5-cycle read transaction, the hard read-txn clock limit is:

`150 MHz / 5 = 30 MHz`

Requests above 30 MHz still run the read burst at 30 MHz because the PIO divider reaches `1.000`.

## Next Plan

1. Remove the remaining software gap by issuing AP DRW burst plus final DP RDBUFF from one PIO/DMA sequence, or by moving final RDBUFF before CPU post-processing.
2. Explore a 4-cycle read transaction. The theoretical cap at 150 MHz is 37.5 MHz, but ACK/data sampling margin must be validated with LA.
3. If 4-cycle timing is too tight, test RP2350 `clk_sys` overclock. At 200 MHz, 5-cycle read could reach 40 MHz while keeping the safer sampling point.
4. Keep write burst separate; current read work should not regress the higher write-only path.
