# 2026-06-17 PIO turnaround target-disconnected retest

## Summary

The previous IO21/IO20 turnaround capture was invalid because the STM32 target was still connected. This report records the retest after the user clarified the target should be disconnected.

## Test Setup

- Firmware: existing debug-marker build from commit `54dc377`
- Host SWDIO: `IO21`
- Test-side pin: `IO20`, connected to `IO21` through 1 kOhm
- SWCLK: `IO22`
- LA channels requested:
  - `CH6`: SWCLK
  - `CH7`: expected SWDIO node
  - `CH15`: IO16 debug marker

## Commands

Firmware selftest:

```powershell
python .\tools\run_swd_turnaround_hid.py --swd-freq 1MHz --repeat 8 --timeout 10 --output capture/swd_turnaround_io21_io20_target_disconnected_1mhz.log
```

LA capture:

```powershell
sigrok-cli --driver kingst-la2016:conn=1.20 --channels CH6,CH7,CH15 --config samplerate=100MHz --config voltage_threshold=1.4-1.4 --triggers CH15=r --samples 200000 --output-file capture/turnaround_io21_io20_target_disconnected_1mhz_ch6_ch7_ch15.sr
```

## First Capture Results

Firmware selftest result:

```text
turnaround selftest done last_ack=0x00 result=released
```

This means the RP2350 PIO input on `IO21` sampled low during the ACK window while `IO20` was driving low through the 1 kOhm link.

LA decode result at the low-phase stable point, 200 ns after each SWCLK falling edge:

```text
window=0 stable_bits12=[1,1,1,1,1,1,1,1,1,1,1,1]
window=1 stable_bits12=[1,1,1,1,1,1,1,1,1,1,1,1]
...
pass=0/8
```

The LA `CH7` trace stayed high for every request, turnaround, and ACK sample in all 8 marker windows.

## Interpretation

The firmware and LA observations conflict:

- Firmware PIO sees `IO21` pulled low and returns ACK `0x00`.
- LA `CH7` sees the line high throughout the entire transaction.

That means `CH7` was not measuring the same electrical node that the PIO was sampling. The most likely wiring issue is that `CH7` is still connected to the target-side SWDIO line or another floating/pulled-up node, not the `IO21`/`IO20` 1 kOhm test node.

## Conclusion

This retest confirms the internal firmware-side release check still passes with the target disconnected, but the external LA capture is not valid for turnaround verification because `CH7` did not observe the IO21 waveform.

Before the next capture, connect LA `CH7` directly to the `IO21`/`IO20` link node. A valid capture must show the request bits and the released turnaround/ACK low window; if CH7 remains high, the probe is still on the wrong node.

## CH7 Fixed Retest

After the user moved `CH7` from target DIO to `IO21`, the same test was repeated.

Firmware command:

```powershell
python .\tools\run_swd_turnaround_hid.py --swd-freq 1MHz --repeat 8 --timeout 10 --output capture/swd_turnaround_io21_ch7_fixed_1mhz.log
```

Capture file:

```text
capture/turnaround_io21_ch7_fixed_1mhz_ch6_ch7_ch15.sr
```

Firmware result:

```text
turnaround selftest done last_ack=0x00 result=released
```

LA decode at the low-phase stable point, 200 ns after each SWCLK falling edge:

```text
window=0 stable_bits12=[1,0,1,0,0,1,0,1,0,0,0,0] ok=True
window=1 stable_bits12=[1,0,1,0,0,1,0,1,0,0,0,0] ok=True
window=2 stable_bits12=[1,0,1,0,0,1,0,1,0,0,0,0] ok=True
window=3 stable_bits12=[1,0,1,0,0,1,0,1,0,0,0,0] ok=True
window=4 stable_bits12=[1,0,1,0,0,1,0,1,0,0,0,0] ok=True
window=5 stable_bits12=[1,0,1,0,0,1,0,1,0,0,0,0] ok=True
window=6 stable_bits12=[1,0,1,0,0,1,0,1,0,0,0,0] ok=True
window=7 stable_bits12=[1,0,1,0,0,1,0,1,0,0,0,0] ok=True
pass=8/8
```

Final interpretation:

- `CH7` now sees the same IO21 node that PIO samples.
- Request bits are the expected DP read request `0xA5`, LSB-first.
- The four low bits after request are one released turnaround bit plus three ACK sample bits, pulled low by `IO20`.
- Firmware ACK `0x00` and LA waveform now agree.

## Final Conclusion

With target disconnected and `CH7` correctly attached to `IO21`, the PIO request/turnaround/ACK path is confirmed correct for this test condition:

- Host drives 8 request bits.
- Host releases SWDIO for exactly one turnaround clock.
- PIO samples ACK after the turnaround bit.
- IO20 can pull the released line low through 1 kOhm, and PIO reads the low ACK window as `0x00`.
