# 2026-06-16 read burst gap diagnosis

## Question

Observed about 35 us gap between two SWD read bursts.

## Root Cause

The current implementation does not run a full 64-word read as one continuous PIO2 burst. `swd_read_ap_block()` splits the read into chunks of 16 AP-DRW read transfers. Between chunks it leaves the PIO2 burst path and performs several CPU-controlled operations:

- Shifts the posted AP read data in RAM.
- Reads the final posted value from `DP_RDBUFF` through the slow `retry_read_dp()` path.
- Tears down the previous PIO2/DMA burst and sets up the next one.

The PIO2 burst function currently reclaims and reconfigures DMA channels, reinitializes the state machine, clears FIFO/IRQ state, switches GPIO ownership to PIO2, waits for the burst, stops PIO2, unclaims DMA, clears FIFO again, and switches pins back to PIO0.

So the gap is mainly:

1. Slow `DP_RDBUFF` read between AP bursts.
2. PIO2 state-machine teardown/reinit.
3. DMA claim/configure/unclaim per burst.
4. CPU-side data shift/parity processing.
5. Pin-function handoff between PIO2 and PIO0.

## Fix Direction

To remove the 35 us gap, the next design should keep PIO2 and DMA resident for the whole block read, and avoid the slow `DP_RDBUFF` transaction between chunks. Practical options:

- Increase the AP read burst chunk from 16 toward 64 when signal timing is stable.
- Keep PIO2 initialized and keep DMA channels claimed across the whole MEM-AP block read.
- Add a PIO2 DP-RDBUFF finalizer or pipeline the final drain so the block does not return to PIO0 between chunks.
- Move parity/data post-processing out of the inter-burst path.

The current 20 MHz stable implementation is intentionally conservative: it prioritizes correctness and fallback over removing all inter-burst CPU work.
