# H750 current issue triage plan

## Current symptom

The RP2350 probe can talk to the STM32H750 SW-DP at low speed:

- DP IDCODE reads correctly: `0x6ba02477`.
- DP writes such as `ABORT`, `SELECT=0`, and `CTRL/STAT=0x50000000` ACK OK.
- `CH2=NRST` capture during DP-only diagnostic stays high, so RP2350 is not
  glitching or holding NRST low in that test.

But the DP power-up state is wrong:

- Current `CTRL/STAT` after power request is always `0x08000040`.
- Earlier successful H750 runs reached `CTRL/STAT=0xf8000040` and then
  `AP_IDR=0x84770001`.
- AP transactions after the missing power ACK are unstable: `AP_CSW` may ACK OK,
  then `AP_TAR` can return protocol ACK `0x07`.

Therefore the failing point is before SRAM benchmark and before HSI-to-PLL
clock initialization. High-speed SWD timing is not the current blocker.

## Most likely causes

1. Target debug/system power domain is not acknowledging DP power-up.
   `0x08000040` has READOK-like state plus a debug-reset-related bit, but lacks
   the high power ACK bits seen in the successful `0xf8000040` state.

2. Target/external state changed after swapping H750/L452 between probes.
   The same RP2350 firmware previously succeeded on H750, so board state,
   another connected probe, reset wiring, target option/security state, or power
   domain state is more likely than a pure PIO protocol bug.

3. Reset/connect interaction may still differ from OpenOCD/hbprobe in a way that
   matters for this target state. OpenOCD's H7 cfg explicitly avoids
   `connect_assert_srst` on AP0 because AXI access is unavailable while SRST is
   asserted. RP2350 currently releases NRST before MEM-AP work, but the first
   DP power-up should be compared directly with a known-good probe.

4. AP access after missing `CDBGPWRUPACK` is undefined for our purposes.
   The occasional ACK OK on `AP_CSW` should not be treated as proof that the
   MEM-AP is alive.

## Exclusions already checked

- SWDIO/SWCLK basic communication is present because DP IDCODE and DP writes are
  ACK OK with correct parity.
- RP2350 NRST glitch during DP-only diagnostic is not present in the captured
  CH2/CH6/CH7 window.
- Changing line reset to hbprobe/CMSIS-DAP-style 64 ones did not change
  `CTRL/STAT`.
- Keil H750 flash algorithm does not explain this stage; it runs after debug
  connection and RAM code execution.
- hbprobe does not contain a hidden H750-specific DP power-up sequence; its
  benchmark runs after standard CMSIS-DAP SWD initialization.

## Recommended triage order

1. Use hbprobe or OpenOCD on the same H750 wiring/state and record the first
   `CTRL/STAT` values before and after DP power-up.
   - Expected good state: `0xf8000040` or at least `CDBGPWRUPACK` set.
   - If hbprobe/OpenOCD also sees `0x08000040`, the target board/debug state is
     the root cause.
   - If hbprobe/OpenOCD succeeds, RP2350 first-connect timing/sequence still
     differs in an important way.

2. Physically isolate debug owners.
   - Disconnect hbprobe/J-Link/ST-Link/OpenOCD adapter from SWDIO, SWCLK, and
     NRST while RP2350 tests.
   - Confirm common GND and target VREF/power are stable.
   - Confirm BOOT0/security/option-byte state has not put the H750 into a mode
     where debug is restricted.

3. Add one RP2350 diagnostic command that does not touch AP:
   - read `DP_IDCODE`;
   - read initial `CTRL/STAT`;
   - write `ABORT=0x1f`;
   - write `CTRL/STAT=0x50000022`;
   - read `CTRL/STAT`;
   - write `CTRL/STAT=0x50000000`;
   - poll `CTRL/STAT`;
   - optionally write `CTRL/STAT=0x50000001` to enable overrun detect only after
     power ACK.
   This makes RP2350 logs directly comparable to OpenOCD ADIv5.

4. Capture known-good and failing first-connect waveforms on the same channels:
   - `CH2=NRST`
   - `CH6=SWCLK`
   - `CH7=SWDIO`
   Compare line reset, JTAG-to-SWD, idle low bits, DP ABORT, SELECT, CTRL/STAT
   request, turnaround, ACK, and read data.

5. Only after `CTRL/STAT` reaches the good power ACK state, resume the original
   benchmark path:
   - reset-halt;
   - read CPUID/DHCSR/DBGMCU;
   - initialize H750 from HSI to 480 MHz;
   - run separate write burst and read burst sweeps.

## Immediate next action

Do not spend time on 20-50 MHz SWD burst timing yet. First run OpenOCD or
hbprobe against the same H750 and capture/log the first DP power-up status. That
single comparison decides whether to debug target state or RP2350 first-connect
sequence.
