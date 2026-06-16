# 2026-06-16 SWD frequency sweep benchmark

## Setup

- Firmware: PIO1 write burst + PIO2 read burst ACK-OK fast path.
- Target: STM32L452RE.
- Target clock: HSI16 + PLL to 80 MHz.
- SRAM base: `0x20001000`.
- Transfer size: 64 words.
- Command: `python .\tools\run_swd_bench_hid.py --timeout 90 --output capture\swd_bench_freq_sweep_20260616.log`.

## Results

| SWD freq | Result | Write | Write rate | Read | Read rate | Failure notes |
| --- | --- | ---: | ---: | ---: | ---: | --- |
| 1 MHz | PASS | 3445 us | 72.6 KiB/s | 3442 us | 72.6 KiB/s |  |
| 2 MHz | PASS | 1775 us | 140.8 KiB/s | 1780 us | 140.4 KiB/s |  |
| 4 MHz | PASS | 925 us | 270.3 KiB/s | 969 us | 258.0 KiB/s |  |
| 8 MHz | PASS | 502 us | 498.0 KiB/s | 574 us | 435.5 KiB/s |  |
| 10 MHz | PASS | 417 us | 599.5 KiB/s | 485 us | 515.5 KiB/s |  |
| 12 MHz | PASS | 365 us | 684.9 KiB/s | 449 us | 556.8 KiB/s |  |
| 14 MHz | PASS | 323 us | 774.0 KiB/s | 413 us | 605.3 KiB/s |  |
| 15 MHz | PASS | 306 us | 817.0 KiB/s | 390 us | 641.0 KiB/s |  |
| 16 MHz | PASS | 294 us | 850.3 KiB/s | 376 us | 664.9 KiB/s |  |
| 17 MHz | PASS | 284 us | 880.3 KiB/s | 378 us | 661.4 KiB/s |  |
| 18 MHz | PASS | 259 us | 965.3 KiB/s | 361 us | 692.5 KiB/s |  |
| 20 MHz | PASS | 254 us | 984.3 KiB/s | 353 us | 708.2 KiB/s |  |
| 22 MHz | FAIL | 233 us | 1073.0 KiB/s | 3541 us | 70.6 KiB/s | read starts with repeated WAIT |
| 24 MHz | FAIL | 206 us | 1213.6 KiB/s | 0 us | 0.0 KiB/s | write phase protocol ACK `0x07` |
| 30 MHz | FAIL | 168 us | 1488.1 KiB/s | 0 us | 0.0 KiB/s | write phase protocol ACK `0x07` |
| 40 MHz | FAIL | 141 us | 1773.0 KiB/s | 0 us | 0.0 KiB/s | write phase protocol ACK `0x07` |
| 50 MHz | FAIL | 120 us | 2083.3 KiB/s | 0 us | 0.0 KiB/s | write phase protocol ACK `0x07` |

## Conclusion

The current implementation is stable through 20 MHz on this STM32L452RE setup. The best passing point in this sweep is 20 MHz:

- Write: 254 us for 64 words, 984.3 KiB/s.
- Read: 353 us for 64 words, 708.2 KiB/s.

The first failure point is 22 MHz. At 22 MHz the write burst still completes, but AP read burst enters repeated WAIT at the start of the read block. At 24 MHz and above, write burst itself becomes unreliable with protocol ACK `0x07`.
