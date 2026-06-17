# 2026-06-17 Read ACK sample delay and high-speed marker

## Summary

Read-only AP `DRW` failed at 22 MHz because the read transaction ACK sample was too early. Logic capture showed the target ACK line stayed high into the next ACK bit window; the firmware decoded WAIT/protocol instead of a clean OK.

The `swd_read_txn` PIO ACK sample points now delay by one extra PIO cycle. Read-only now passes at 22.5 MHz and fails at 22.8-23 MHz due data/parity or follow-up RDBUFF/protocol errors.

## Changes

- Added a function-local high-speed marker pulse in `stm32l452_target.c`, immediately before the timed high-speed section.
- Removed the old main-level benchmark marker, which fired before read-only SRAM preload and was too early for captures.
- Delayed the three ACK sample points in `swd_read_txn` from `[1]` to `[2]`.

Only ACK sampling was delayed. Read data sampling is unchanged.

## Capture

22 MHz read-only failure before the ACK delay:

```text
capture/l452_read_dataonly_22mhz_marker_5m_ch6_ch7_ch15.sr
capture/l452_read_dataonly_22mhz_marker_5m_swd_pd.txt
capture/l452_read_dataonly_22mhz_marker_5m_decode_mw3.csv
```

The first high-speed AP `DRW` read request was visible near the high-speed marker. The edge view showed the ACK transition arriving late enough that the previous sample point could decode WAIT/protocol.

## Results

Read-only results after ACK delay:

| SWD freq | Result | Read time | Read speed | Notes |
| --- | --- | ---: | ---: | --- |
| 20 MHz | pass | 2724 us | 180.7 KiB/s | baseline pass |
| 22 MHz | pass | 2708 us | 181.8 KiB/s | fixed |
| 22 MHz repeat | pass | 2699 us | 182.4 KiB/s | confirm |
| 22.5 MHz | pass | 2702 us | 182.2 KiB/s | current stable ceiling |
| 22.8 MHz | fail | 136 us before failure | not meaningful | RDBUFF/protocol after first reads |
| 23 MHz | fail | 111 us before failure | not meaningful | parity/data error |
| 25 MHz | fail | 112 us before failure | not meaningful | parity/data error |

Representative 22.5 MHz pass:

```text
22 MHz mode=read: ok=1 words=126 write=69246 us 7.1 KiB/s read=2702 us 182.2 KiB/s
verify_err=0 xfer_err=0 ack_ok=252 wait=0 proto=0 parity=0 rd_i=126 ap_ack=0x01
```

Representative 23 MHz failure:

```text
23 MHz mode=read: ok=0 words=126 write=69248 us 7.1 KiB/s read=111 us 4434.1 KiB/s
xfer_err=1 ack_ok=5 proto=0 parity=1 last_ack=0x01 last_data=0x3b9379b8 p=1/0 rd_i=2
```

## Interpretation

Read ACK timing was one real limiter and is now fixed up to 22.5 MHz. The next limiter is data sampling/parity near 23 MHz. That should be tuned separately from ACK by moving the data sample point or changing the read PIO cadence.

Write path status remains much stronger: AP `DRW` linear write passes at 60 MHz. Full read-write benchmark is still read-limited.

## Next Plan

1. Capture 22.5 MHz pass and 23 MHz fail data windows.
2. Move read data sample point later or earlier based on the captured bit edge.
3. Re-test read-only 23/24/25 MHz.
4. After read is stable, re-run combined `rw` benchmarks and then increase read chunk size beyond 1.
