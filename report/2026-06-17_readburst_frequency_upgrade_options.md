# Read burst frequency upgrade options

Date: 2026-06-17

## Current state

The current read burst fast path uses `swd_read_txn` in `pio/swd_pio.pio`,
running on `pio2`. The firmware computes the read transaction divider with:

```c
#define SWD_RTXN_PIO_CYCLES 6.0f
rtxn_div = clk_sys / (requested_swd_hz * SWD_RTXN_PIO_CYCLES);
if (rtxn_div < 1.0f) {
    rtxn_div = 1.0f;
}
```

With the present `clk_sys = 150 MHz`, the current structural ceiling is:

```text
150 MHz / 6 cycles = 25 MHz
```

So any requested read-burst frequency above 25 MHz is clamped to an actual
`swd_read_txn` divider of 1.0. For example, a `--swd-freq 26MHz` read run does
not mean the burst loop really generated 26 MHz; the AP read burst body is still
about 25 MHz. Failures at 27 MHz and above can also involve the trailing
`DP_RDBUFF` ordinary read transaction, which uses the non-burst PIO path after
the AP read burst to recover the final posted AP read value.

## Current read transaction cycle sources

In `swd_read_txn`, the data loop is:

```pio
datloop:
    nop             side 0 [2]
    in pins, 1      side 0
    jmp x-- datloop side 1 [1]
```

That is 6 PIO cycles per data bit:

- 3 cycles low before sampling
- 1 cycle sample while still low
- 2 cycles high and loop

The request and ACK parts also use conservative delayed timing. This was useful
for stability and for sampling after the SWCLK falling edge, but it fixes the
fast-path read ceiling at about 25 MHz on a 150 MHz PIO clock.

## Upgrade paths

### Path 1: single-SM 5-cycle reader

Change the read data loop to about 5 cycles/bit:

```pio
datloop:
    nop             side 0 [1]
    in pins, 1      side 0
    jmp x-- datloop side 1 [1]
```

Expected ceiling:

| clk_sys | theoretical read data ceiling |
|---:|---:|
| 150 MHz | 30 MHz |
| 200 MHz | 40 MHz |
| 240 MHz | 48 MHz |

Pros:

- Smallest code change.
- Keeps one PIO state machine and current DMA/result format.
- Sampling remains delayed after the falling edge by about 2 PIO cycles.

Risks:

- Request/ACK/data cycle counts must be kept consistent or logs must report
  effective per-phase clocks.
- At 150 MHz, sample point moves from about 20 ns after falling edge to about
  13 ns, so it needs waveform validation on H750.

Expected practical result:

- H750 likely 28-30 MHz if signal integrity is clean.

### Path 2: single-SM 4-cycle reader

Change the read transaction loop to 4 cycles/bit. One possible data loop shape:

```pio
datloop:
    nop             side 0
    in pins, 1      side 0
    jmp x-- datloop side 1 [1]
```

Expected ceiling:

| clk_sys | theoretical read data ceiling |
|---:|---:|
| 150 MHz | 37.5 MHz |
| 200 MHz | 50 MHz |
| 240 MHz | 60 MHz |

Pros:

- Still one PIO state machine.
- Theoretical ceiling is high enough to overlap the likely useful H750 range.

Risks:

- At 150 MHz, sample point can be only about 6.7 ns after SWCLK falling edge
  depending on exact instruction placement.
- If changed to delay the sample more, SWCLK high time may become very short.
- ACK sampling and turnaround must be revalidated; failures may look like
  `last_ack=0x07`, parity errors, or short bursts with protocol errors.

Expected practical result:

- 30-37.5 MHz may be reachable, but this needs CH6/CH7/CH15 validation.

### Path 3: two-SM read fast path

Split the read transaction into cooperating PIO state machines:

- SM A drives SWCLK/SWDIO request and turnaround.
- SM B samples ACK/data/parity at a fixed phase and pushes raw response bits.

If both state machines are started synchronously, SM B can sample one bit every
2 PIO cycles while SM A generates a 2-cycle SWCLK. This is a much more aggressive
fast path.

Expected ceiling:

| clk_sys | theoretical read sampling ceiling |
|---:|---:|
| 150 MHz | 75 MHz |
| 200 MHz | 100 MHz |
| 240 MHz | 120 MHz |

Pros:

- Matches the write-only architecture class; write-only already reaches the
  75 MHz divider=1 limit at 150 MHz.
- Removes the single-SM branch/sample/clock overhead from the steady-state data
  section.

Risks:

- ACK OK handling becomes fast-path only: the sampler may clock data bits even
  when ACK is WAIT/FAULT. CPU must detect this from sampled ACK bits, abort the
  burst, line-reset/recover, and retry slow path.
- Synchronization between clock SM and sample SM must be proven with fake-target
  tests and real CH6/CH7/CH15 captures.
- Result packing becomes more complex because each transfer has ACK + 32 data
  bits + parity.

Expected practical result:

- 40-60 MHz is a realistic first target on H750 if signal integrity and SWDIO
  turnaround are clean.
- 75 MHz is the 150 MHz PIO theoretical limit, but it should be treated as an
  experimental ceiling, not an expected stable product frequency.

### Path 4: increase RP2350 clk_sys

Keep the current PIO program but raise `clk_sys`.

Expected ceiling with current 6-cycle reader:

| clk_sys | current 6-cycle ceiling |
|---:|---:|
| 150 MHz | 25 MHz |
| 180 MHz | 30 MHz |
| 200 MHz | 33.3 MHz |
| 240 MHz | 40 MHz |

Pros:

- Minimal PIO rewrite.
- Helps every PIO path.

Risks:

- Overclocking can affect USB CDC/HID stability, flash timing, and board-to-board
  margin.
- It does not reduce transaction overhead; it only scales the same design.

Expected practical result:

- Useful as a later multiplier after a 4/5-cycle reader is stable.
- Not the first fix if the goal is a robust HB Probe product path.

## Recommended sequence

1. Add firmware logging of actual effective clocks:
   - requested SWD frequency
   - `rtxn_div`
   - effective `swd_read_txn` frequency
   - effective ordinary TX/RX frequency used by trailing `DP_RDBUFF`

2. Implement a compile-time selectable `swd_read_txn_5cyc` and verify:
   - fake target / loopback first
   - H750 read-only sweep
   - CH6/CH7/CH15 capture at first failing frequency

3. Implement `swd_read_txn_4cyc` if 5-cycle is stable:
   - target: 30-37.5 MHz at 150 MHz `clk_sys`
   - validate ACK/data/parity separately with sigrok decode

4. Only after single-SM 4-cycle is understood, prototype the two-SM read fast
   path:
   - assume ACK OK
   - CPU post-checks ACK/parity
   - fallback line reset / slow path on non-OK ACK

## Expected upper limits

Conservative product target:

- 30 MHz read burst with a 5-cycle single-SM reader.

Aggressive product target:

- 37.5 MHz read burst with a 4-cycle single-SM reader at 150 MHz `clk_sys`.

Experimental target:

- 40-60 MHz using a two-SM sampler/clock fast path, or using a 4-cycle reader
  plus higher `clk_sys`.

The final HB Probe LA/SWD product path should report requested and actual SWD
frequencies explicitly, because current logs can otherwise imply that a clamped
PIO path is running faster than it really is.

