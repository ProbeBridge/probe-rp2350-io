# 2026-06-17 Read-only data-stage setup split

## Summary

Read-only benchmark now keeps SRAM preload and AP `CSW/TAR/RDBUFF` setup at the connect clock. The high-speed timed section now measures only the AP `DRW` read data path.

This removes setup as a possible cause of the 22 MHz read-only failure. The failure remains in the AP `DRW` read fast path.

## Changes

- Added `swd_mem_read_block32_setup()`.
- Added `swd_mem_read_block32_data()`.
- Refactored `swd_mem_read_block32()` to use setup plus data stage.
- Changed read-only benchmark:
  - preload SRAM pattern at `connect_hz`;
  - setup AP read at `connect_hz`;
  - switch to benchmark SWCLK only for AP `DRW` read data stage.
- Updated log text:

```text
read-only preload and CSW/TAR setup use connect clock 100000 Hz outside timed burst
```

## Validation

Build and USB auto-flash passed.

Read-only results:

| SWD freq | Result | Read time | Read speed | Notes |
| --- | --- | ---: | ---: | --- |
| 20 MHz | pass | 2721 us | 180.9 KiB/s | setup outside timed path |
| 22 MHz | fail | 152 us before failure | not meaningful | AP read fast path reports WAIT/protocol |
| 24 MHz | fail | 105 us before failure | not meaningful | AP read fast path reports WAIT/protocol |

Representative 20 MHz pass:

```text
20 MHz mode=read: ok=1 words=126 write=69265 us 7.1 KiB/s read=2721 us 180.9 KiB/s
verify_err=0 xfer_err=0 ack_ok=252 wait=0 proto=0 rd_i=126 ap_ack=0x01
```

Representative 22 MHz failure:

```text
22 MHz mode=read: ok=0 words=126 write=69248 us 7.1 KiB/s read=152 us 3238.1 KiB/s
xfer_err=1 ack_ok=2 wait=1 proto=1 last_ack=0x07 rd_i=1 rd_wait=1 ap_ack=0x02
```

## Interpretation

Moving setup out of the high-speed read path did not raise the 22 MHz boundary. The read failure is in the AP `DRW` read transaction itself or in the current WAIT recovery after a fast-path read.

The write path is no longer the limiter: AP `DRW` linear write has passed at 60 MHz. Read path tuning is now the main work needed for the final high-performance SWD target.

## Next Plan

1. Capture 20 MHz read pass and 22 MHz read fail with CH6/CH7/CH15.
2. Decode the first failing AP `DRW` read ACK at 22 MHz.
3. If ACK is false WAIT, delay read PIO ACK sample.
4. If ACK is true WAIT, make CPU fallback switch to connect clock before recovery and retry.
