# TODO

## Current Baseline

- H750 HSI64 -> PLL1 480 MHz initialization is working.
- 5-cycle PIO read transaction passes H750 read-only SRAM benchmark through an effective 30 MHz read transaction clock at RP2350 `clk_sys=150 MHz`.
- H750 write-only path has separately reached higher clocks; keep write and read PIO programs independent.
- Current local build command for this baseline:
  `.\build_flash.ps1 -Board pico2 -DebugMarker -Read5Cyc`

## Next Engineering Tasks

1. Merge AP DRW read burst and final DP RDBUFF into one PIO/DMA sequence.
   The RDBUFF read now uses the PIO fast path, but it is still a separate software step.
2. Prototype a 4-cycle read transaction.
   At `clk_sys=150 MHz`, the theoretical read clock cap becomes 37.5 MHz.
3. Evaluate RP2350 `clk_sys` overclock for the safer 5-cycle read path.
   At 200 MHz, 5-cycle read can theoretically reach 40 MHz.
4. Keep LA-assisted decode in the loop for every timing change.
   Decode at the PIO-equivalent sampling point, not only at the sigrok decoder default edge point.
5. Build a repeatable read/write sweep script that records effective clocks, throughput, and first error.
6. Update host scripts so user-facing commands default to the renamed project directory.
7. Review tracked capture artifacts and decide which historical captures should remain in git.

## Product Direction

1. Keep this repository focused on RP2350 native IO/SWD timing experiments.
2. Do not expand into full DAPLink/CMSIS-DAP unless the HB Probe product path requires it.
3. Use the proven fast paths here as input for the later HB Probe native driver integration.
