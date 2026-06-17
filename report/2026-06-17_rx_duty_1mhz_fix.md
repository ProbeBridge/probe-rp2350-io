# 1MHz rdata SWCLK duty fix

## Problem

During 1MHz initialization, the rdata phase had a visibly low SWCLK high duty cycle, about 20%.

Root cause was the generic `swd_rx` PIO program used by normal `swd_read_dp()` / `swd_read_ap_reg()` paths. Its per-bit loop had 5 PIO cycles:

- 4 cycles with `side 0`
- 1 cycle with `side 1`

That produces about 20% high duty even when the nominal SWCLK frequency is correct.

## Change

Changed `pio/swd_pio.pio` `swd_rx` bit loop to 4 cycles per bit:

- 2 cycles with `side 0`
- 2 cycles with `side 1`

Also changed `SWD_RX_PIO_CYCLES` from `5.0f` to `4.0f`, so requested frequencies such as 1MHz remain correct after the PIO instruction count change.

This affects the normal read-data path and turnaround helper that use `swd_rx`. The fast burst reader `swd_read_txn` was not changed in this step.

## Verification

Build:

```text
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```

USB auto flash:

```text
powershell -NoProfile -ExecutionPolicy Bypass -File .\build_flash.ps1 -SkipBuild
```

Capture:

```text
CH6 = SWCLK
CH7 = SWDIO
samplerate = 100MHz
trigger = CH6 falling edge
capture = capture/rx_duty_fix_1mhz_ch6_ch7.sr
```

Measured CH6 active pulse statistics:

```text
high avg = 49.46 samples = 494.6 ns
low  avg = 52.08 samples = 520.8 ns
duty     = 48.7%
```

The dominant half-cycle buckets are 50 samples high and 50 samples low at 100MHz sampling, matching the expected 1MHz near-50% clock.

## Current target state

The H750 target still failed reset-halt during this capture:

```text
reset-halt failed ... last_swd ack=0x07
```

That is consistent with the previous target-side PWR/DP state issue and is separate from the SWCLK duty fix. The next hardware step is still to power-cycle the H750 target before re-testing clock init and burst performance.
