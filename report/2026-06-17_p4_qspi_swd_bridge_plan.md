# ESP32-P4 QSPI To RP2350 SWD Bridge Plan

## Summary

The intended product path is not a mode-switched QSPI/SWD test tool. ESP32-P4 should keep a QSPI master link active to RP2350 while RP2350 executes SWD transactions. RP2350 owns SWD timing generation and uses ring buffers to exchange command/result frames with ESP32-P4.

## Required Resource Model

The previous idea of dynamically loading QSPI slave is not suitable because QSPI must remain available while SWD commands are running. The resource plan is:

```text
pio0: SWD ordinary tx/rx/reqack/rx_data
pio1: dynamic SWD burst slot, read-burst or write-burst
pio2: always-on QSPI slave
```

This works because read burst and write burst are not used at the same time. The dynamic resource should be the SWD burst program, not the QSPI slave.

## Data Path

```text
OpenOCD -> ESP32-P4 -> QSPI write -> RP2350 rx_ring
RP2350 command executor -> SWD PIO/DMA
SWD result -> RP2350 tx_ring -> QSPI read -> ESP32-P4 -> OpenOCD
```

The P4 should send batch commands such as `AP_READ_BURST` and `AP_WRITE_BURST`. It should not forward bit-level SWD operations.

## First Implementation Milestones

1. Refactor current SWD code so `pio1` is a reusable burst PIO slot.
2. Keep QSPI slave resident on `pio2`.
3. Implement QSPI write path into `rx_ring`.
4. Implement QSPI read path from `tx_ring`.
5. Add a minimal command executor for `GET_STATUS`, `SET_CLOCK`, `DP_READ`, `DP_WRITE`, `AP_READ_BURST`, and `AP_WRITE_BURST`.
6. Use LA to verify QSPI frame timing and SWD timing separately before linking them end-to-end.

## Protocol Constraints

- Start with QSPI-only mode. Do not implement 1-bit SPI command entry in the first version.
- Use fixed frame headers with opcode, sequence, length, and status/CRC.
- Add ring flow-control fields: `rx_free`, `tx_used`, and error flags.
- Use an RP2350-to-P4 sideband `READY/IRQ` GPIO if possible.
- For QSPI reads, require dummy cycles or status-first polling so RP2350 can guarantee valid TX data.

## Risk

The main risk is not PIO state-machine count. It is PIO instruction memory and DMA arbitration. Keeping QSPI on `pio2` and moving SWD read/write burst into a single dynamic slot on `pio1` keeps the design feasible.
