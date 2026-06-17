# 2026-06-17 PIO turnaround IO21/IO20 report

## Summary

This task changed the RP2350 SWDIO host pin from `IO28` to `IO21` and added a dedicated PIO turnaround selftest for the new wiring:

- Host SWDIO: `IO21`
- Test-side DIO pull/observe pin: `IO20`, connected to `IO21` through 1 kOhm
- SWCLK: `IO22`
- Debug marker: `IO16` / LA `CH15`

The selftest uses HID command `0x21`. During the test, firmware drives `IO20` low through the 1 kOhm link. If the PIO host releases `IO21` during turnaround/ACK, the SWDIO line is pulled low and the PIO ACK sample reads `0x00`.

## Code Changes

- `src/swd_host.h`
  - Changed `SWDIO_PIN` to `21`.
  - Added `SWDIO_TEST_PIN` as `20`.
  - Added `swd_turnaround_selftest()`.
- `src/swd_host.c`
  - Added `swd_turnaround_selftest()` using the existing `swd_req_ack` PIO path.
  - The test sends DP read request `0xA5` LSB-first, releases SWDIO, samples turnaround+ACK while `IO20` pulls the line low, then emits a short post-pattern.
- `src/main.c`
  - Added HID command `0x21` for the turnaround selftest.
- `tools/run_swd_turnaround_hid.py`
  - Added a CDC+HID helper that opens CDC first, then sends command `0x21`.

## Verification

Build and flash:

```powershell
python .\tools\run_swd_turnaround_hid.py --flash --debug-marker --swd-freq 1MHz --repeat 8 --timeout 10 --output capture/swd_turnaround_io21_io20_1mhz.log
```

Firmware result:

```text
turnaround selftest done last_ack=0x00 result=released
```

Logic analyzer capture:

```text
capture/turnaround_io21_io20_1mhz_ch6_ch7_ch15.sr
```

Capture setup:

- `CH6`: SWCLK
- `CH7`: SWDIO on IO21/IO20 link
- `CH15`: IO16 debug marker
- Sample rate: 100 MHz
- Trigger: `CH15` rising edge

Decoded at the SWCLK low-phase stable point, 200 ns after each falling edge:

```text
stable_bits12 = [1,0,1,0,0,1,0,1,0,0,0,0]
pass = 8/8 marker windows
```

Interpretation:

- First 8 bits are the expected DP read request `0xA5`, LSB-first: `1,0,1,0,0,1,0,1`.
- The next 4 low bits are one released turnaround cycle plus three ACK sample cycles pulled low by `IO20`.
- The PIO code drops the first released bit with `raw >> 1` and returns the following three ACK bits; with `IO20` held low this correctly returns `0x00`.

## Conclusion

The `swd_req_ack` PIO turnaround is correct for the current IO21/IO20 setup:

- Host drives the 8 request bits.
- Host releases SWDIO for exactly one turnaround clock before ACK sampling.
- The released line is externally pulled low by IO20 through 1 kOhm.
- PIO samples three ACK bits after the turnaround bit, not including the turnaround bit.

One important measurement detail: request data changes and SWCLK falling are intentionally simultaneous, so request bits should be checked after the falling edge in the low-phase stable window, not at the exact edge sample.

## Remaining Limitation

This test confirms host release and ACK-window alignment using a constant low test-side drive. It does not yet emulate a real target ACK `001`. A later fake-target test can drive `turnaround=Z/0, ACK=1,0,0`, but the current PIO instruction memories are already effectively full (`PIO1` and `PIO2` use 32-instruction programs), so that should be done as a temporary special test build or with a CPU/timer-driven IO20 pattern.
