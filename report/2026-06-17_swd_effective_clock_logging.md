# SWD effective clock logging

Date: 2026-06-17

## Change

Added firmware-side clock reporting for each SWD PIO path:

- `tx`: generic host-driven transmit path
- `rx`: generic host-driven receive path
- `reqack`: request + turnaround + ACK path
- `wdata`: write burst transaction path
- `rtxn`: read burst transaction path

The reporting uses the same SDK 16.8 divider calculation used by
`pio_sm_set_clkdiv()`, then computes effective frequency from:

```text
effective_hz = clk_sys / (pio_cycles_per_bit * divider)
```

This avoids confusing requested SWD frequency with the frequency a given PIO
program can actually generate.

## Verification

Built and flashed with:

```powershell
.\build_flash.ps1 -Board pico2 -DebugMarker
```

The build and RP2350 USB auto-flash both passed.

## H750 read 26 MHz

Command:

```powershell
python .\tools\run_swd_single_hid.py --target h750 --mode read --swd-freq 26MHz --connect-freq 100kHz --timeout 45 --output capture\swd_h750_read_26mhz_clockinfo.log
```

Clock report:

```text
swd_clock benchmark req=26000000Hz sys=150000000Hz
 tx cyc=4 div=1.441 eff=26016260Hz
 rx cyc=4 div=1.441 eff=26016260Hz
 reqack cyc=4 div=1.441 eff=26016260Hz
 wdata cyc=2 div=2.883 eff=26016260Hz
 rtxn cyc=6 div=1.000 eff=25000000Hz
```

Benchmark result:

```text
26000000 Hz mode=read: ok=1 read=374 us verify_err=0 xfer_err=0
```

Interpretation: the request is 26 MHz, but the read-burst PIO path is clamped
to 25 MHz because `rtxn` uses 6 cycles/bit and divider cannot go below 1.0.

## H750 read 30 MHz

Command:

```powershell
python .\tools\run_swd_single_hid.py --target h750 --mode read --swd-freq 30MHz --connect-freq 100kHz --timeout 45 --output capture\swd_h750_read_30mhz_clockinfo.log
```

Clock report:

```text
swd_clock benchmark req=30000000Hz sys=150000000Hz
 tx cyc=4 div=1.250 eff=30000000Hz
 rx cyc=4 div=1.250 eff=30000000Hz
 reqack cyc=4 div=1.250 eff=30000000Hz
 wdata cyc=2 div=2.500 eff=30000000Hz
 rtxn cyc=6 div=1.000 eff=25000000Hz
```

Benchmark result:

```text
30000000 Hz mode=read: ok=0 read=355 us verify_err=1 xfer_err=0
```

Interpretation: the read-burst body is still 25 MHz, while the surrounding
generic TX/RX/REQACK paths run at 30 MHz. This mixed-frequency behavior can
corrupt the posted-read sequence even when the burst transaction itself does not
raise a protocol error.

## Conclusion

The firmware now exposes the actual per-path PIO frequency. This confirms:

- requested frequency above 25 MHz does not increase current `rtxn` read burst
  speed
- `rtxn` is the current read-burst frequency bottleneck
- ordinary trailing transactions can still run at the requested higher frequency
  and affect read-only benchmark correctness

## Next plan

1. Implement a compile-time selectable 5-cycle `swd_read_txn` variant.
2. Update the reported `rtxn` cycle count with that variant.
3. Re-test H750 read-only at 26, 28, 30, and 32 MHz.
4. If 5-cycle is stable, move to a 4-cycle reader and repeat waveform decode.

