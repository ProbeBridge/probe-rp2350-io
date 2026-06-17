# TODO

## Current Baseline

- H750 HSI64 -> PLL1 480 MHz initialization is working.
- 5-cycle PIO read transaction passes H750 read-only SRAM benchmark through an effective 30 MHz read transaction clock at RP2350 `clk_sys=150 MHz`.
- H750 write-only path has separately reached higher clocks; keep write and read PIO programs independent.
- Current local build command for this baseline:
  `.\build_flash.ps1 -Board pico2 -DebugMarker -Read5Cyc`

## Next Engineering Tasks

1. Add the ESP32-P4 QSPI command bridge architecture described below.
   QSPI must stay resident while RP2350 executes SWD commands.
2. Refactor SWD burst PIO allocation so read burst and write burst share one dynamic burst slot.
   `pio1` should become the reusable SWD burst PIO; load read or write burst as needed.
3. Keep `pio2` reserved for always-on QSPI slave.
   The QSPI slave receives command/data frames from ESP32-P4 and returns result frames from `tx_ring`.
4. Merge AP DRW read burst and final DP RDBUFF into one PIO/DMA sequence.
   The RDBUFF read now uses the PIO fast path, but it is still a separate software step.
5. Prototype a 4-cycle read transaction.
   At `clk_sys=150 MHz`, the theoretical read clock cap becomes 37.5 MHz.
6. Evaluate RP2350 `clk_sys` overclock for the safer 5-cycle read path.
   At 200 MHz, 5-cycle read can theoretically reach 40 MHz.
7. Keep LA-assisted decode in the loop for every timing change.
   Decode at the PIO-equivalent sampling point, not only at the sigrok decoder default edge point.
8. Build a repeatable read/write sweep script that records effective clocks, throughput, and first error.
9. Update host scripts so user-facing commands default to the renamed project directory.
10. Review tracked capture artifacts and decide which historical captures should remain in git.

## ESP32-P4 QSPI Command Bridge Plan

OpenOCD should continuously send batch programming commands to ESP32-P4. ESP32-P4 acts as QSPI master and streams command frames into RP2350. RP2350 is responsible for generating SWD timing and returning results.

Data flow:

```text
OpenOCD
  -> ESP32-P4
  -> QSPI master write
  -> RP2350 rx_ring
  -> RP2350 command executor
  -> RP2350 PIO SWD tx/rx/read-burst/write-burst
  -> RP2350 tx_ring
  -> QSPI slave read
  -> ESP32-P4
  -> OpenOCD
```

PIO allocation target:

```text
pio0: SWD ordinary tx/rx/reqack/rx_data, always available
pio1: SWD burst dynamic slot, load read-burst or write-burst on demand
pio2: QSPI slave, always resident
```

DMA/ring-buffer model:

```text
QSPI RX DMA -> rx_ring -> CPU command parser
SWD executor -> tx_ring -> QSPI TX DMA
SWD burst DMA remains local to the active burst transaction
```

Initial command set should be coarse-grained, not bit-level SWD forwarding:

- `SET_CLOCK`
- `RESET_HALT`
- `DP_READ`
- `DP_WRITE`
- `AP_READ`
- `AP_WRITE`
- `AP_READ_BURST`
- `AP_WRITE_BURST`
- `GET_STATUS`
- `ABORT_RECOVER`

QSPI protocol notes:

- Default to QSPI mode only; do not implement 1-bit SPI entry for the first version.
- Use fixed-size frame headers with length, sequence, opcode, and CRC/status.
- Provide flow control with ring status: `rx_free`, `tx_used`, and error flags.
- Prefer a sideband GPIO from RP2350 to ESP32-P4 for `READY/IRQ` so P4 does not need aggressive polling.
- QSPI read operations need dummy cycles or a status-first read path so RP2350 can guarantee valid TX data.
- QSPI pins must be separate from SWD pins.

## Product Direction

1. Keep this repository focused on RP2350 native IO/SWD timing experiments.
2. Do not expand into full DAPLink/CMSIS-DAP unless the HB Probe product path requires it.
3. Use the proven fast paths here as input for the later HB Probe native driver integration.
