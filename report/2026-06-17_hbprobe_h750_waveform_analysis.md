# hbprobe H750 SWD waveform analysis

## Input

Capture:

```text
G:\agent_test_project\daplinkv2_hw\skill\captures\swd_dap_marker_gap_10m_4k_20260617_111333.sr
```

Sigrok metadata:

- Samplerate: 100 MHz
- Samples: 10000446
- Active channels: CH3, CH4, CH8, CH9

Decoded with:

```powershell
sigrok-cli --input-file <capture.sr> -P swd:swclk=CH9:swdio=CH8 -A swd --protocol-decoder-samplenum
```

## Channel mapping

- `CH9`: SWCLK. Median half-period is 5 samples at 100 MHz, so SWCLK is 10 MHz.
- `CH8`: SWDIO.
- `CH3`: per-SWD-transfer marker. It matches 725 of 726 decoded SWD requests.
- `CH4`: higher-level DAP command/group marker.

Marker statistics:

- CH3 pulses: 725
  - median duration: 5.05 us
  - median request lead: 0.23 us
- CH4 pulses: 114
  - median duration: 24.01 us
  - median group gap: 129.33 us

## First-connect sequence observed

The capture starts with a standard SWJ switch:

```text
98893-99469   LINERESET
99469-99643   JTAG->SWD
99654-100225  LINERESET
127166-127285 IDCODE
127311-127332 OK
127356-127752 0x6ba02477
```

The first H750 DP power-up sequence is:

```text
142392-142489 W ABORT
142511-142527 OK
142575-143039 0x0000001e

143207-143283 RDBUFF
143299-143316 OK
143330-143701 0xca8138ef

154065-154170 W SELECT
154189-154205 OK
154253-154658 0x00000000

154824-154904 W CTRL/STAT
154920-154936 OK
154965-155313 0x50000022

155473-155547 R CTRL/STAT
155565-155583 OK
155598-155978 0xf8000040

156154-156231 W CTRL/STAT
156246-156262 OK
156292-156630 0x50000000

156784-156857 R CTRL/STAT
156873-156889 OK
156901-157199 0xf8000040
```

This proves hbprobe can bring the same H750 DP to the good power ACK state
`0xf8000040`.

## Difference from current RP2350 path

Current RP2350 diagnostics already match the broad OpenOCD-style power request,
but differ from this hbprobe waveform in important details:

1. hbprobe writes `ABORT=0x1e`, not `0x1f`.
   - RP2350 currently uses `0x1f`.
   - Bit 0 is `DAPABORT`; hbprobe clears sticky conditions without issuing a
     DAP abort.

2. hbprobe reads `RDBUFF` immediately after `ABORT`.
   - RP2350 currently goes from `ABORT` to `SELECT`/`CTRLSTAT` without this
     read.
   - This may drain stale posted AP/DP state before power-up.

3. hbprobe writes `CTRL/STAT=0x50000022` first, reads it, then writes
   `0x50000000`.
   - RP2350 has a diagnostic variant for this, but it was not combined with
     `ABORT=0x1e` plus the post-abort `RDBUFF`.

4. hbprobe has a large host-side gap before IDCODE and between DAP groups, but
   inside a group SWD transfers are tight.
   - Median idle between adjacent SWD transfers inside a group is about
     1.66 us.
   - The larger 100-600 us gaps are host/DAP scheduling, not required by SWD.

## Interpretation

This capture moves the likely root cause away from target-only failure. hbprobe
can power up H750 debug successfully in the captured state, while RP2350 reads
`CTRL/STAT=0x08000040`.

The next RP2350 experiment should reproduce the hbprobe DP sequence exactly
before changing any high-speed burst code:

1. SWJ line reset / JTAG-to-SWD / line reset.
2. Read IDCODE.
3. Write `ABORT=0x1e`.
4. Read `RDBUFF`.
5. Write `SELECT=0`.
6. Write `CTRL/STAT=0x50000022`.
7. Read `CTRL/STAT`.
8. Write `CTRL/STAT=0x50000000`.
9. Poll/read `CTRL/STAT`.

Expected pass result: `CTRL/STAT=0xf8000040`.

If this exact sequence still reads `0x08000040`, then capture RP2350 and hbprobe
first-connect windows side by side and compare SWDIO turnaround and request/data
bit timing. If it passes, fold the exact DP init sequence into
`swd_memap_init_once()` and resume H750 reset-halt/480 MHz SRAM benchmark work.
