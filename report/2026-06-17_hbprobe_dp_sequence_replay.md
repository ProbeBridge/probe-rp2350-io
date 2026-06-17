# hbprobe DP sequence replay on RP2350

## Change

Added a DP-only diagnostic sentinel:

```powershell
python .\tools\run_swd_single_hid.py --mode diag --tar-addr 0xfffffffc
```

This replays the DP power-up sequence decoded from the hbprobe H750 waveform:

1. read `DP_IDCODE`
2. write `ABORT=0x0000001e`
3. read `RDBUFF`
4. write `SELECT=0`
5. write `CTRL/STAT=0x50000022`
6. read `CTRL/STAT`
7. write `CTRL/STAT=0x50000000`
8. poll `CTRL/STAT`

## Build and flash

```powershell
.\build_flash.ps1 -Board pico2
```

Build and USB auto-flash completed successfully.

## Test results

At 1 MHz:

```powershell
python .\tools\run_swd_single_hid.py --mode diag --swd-freq 1MHz --tar-addr 0xfffffffc --timeout 20 --output capture\swd_h750_dp_hbprobe_seq_1mhz.log
```

Result:

```text
DP_IDCODE      value=0x6ba02477 ack=OK
DP_ABORT_1E    value=0x0000001e ack=OK
DP_RDBUFF      value=0x411fc271 ack=OK
DP_SELECT_0    value=0x00000000 ack=OK
DP_CTRL_WRITE1 value=0x50000022 ack=OK
DP_CTRL_READ1  value=0x08000044 ack=OK, no CDBGPWRUPACK
DP_CTRL_WRITE2 value=0x50000000 ack=OK
DP_CTRL_POLL   value=0x08000040 ack=OK, no CDBGPWRUPACK
```

At 10 MHz:

```powershell
python .\tools\run_swd_single_hid.py --mode diag --swd-freq 10MHz --tar-addr 0xfffffffc --timeout 20 --output capture\swd_h750_dp_hbprobe_seq_10mhz.log
```

Result was the same: `CTRL/STAT` stayed at `0x08000044` after
`0x50000022`, then `0x08000040` after `0x50000000`.

## RP2350 waveform decode

Captured RP2350 replay at 10 MHz:

```text
capture\rp2350_h750_hbprobe_seq_10mhz_ch2_ch6_ch7.sr
```

Decoded with:

```powershell
sigrok-cli --input-file capture\rp2350_h750_hbprobe_seq_10mhz_ch2_ch6_ch7.sr -P swd:swclk=CH6:swdio=CH7 -A swd --protocol-decoder-samplenum
```

Key decoded sequence:

```text
IDCODE       -> 0x6ba02477 OK
W ABORT      -> 0x0000001e OK
RDBUFF       -> 0x411fc271 OK
W SELECT     -> 0x00000000 OK
W CTRL/STAT  -> 0x50000022 OK
R CTRL/STAT  -> 0x08000044 OK
```

After this read, sigrok decodes the next region as `IDCODE NOREPLY/ERROR`
before later `R CTRL/STAT` polls. The firmware log still reports the
`DP_CTRL_WRITE2` ACK OK, so this is probably a decoder resynchronization or
read-to-write boundary timing artifact. It does show that RP2350's read-to-next
request gap is much shorter than hbprobe's:

- hbprobe `R CTRL/STAT data -> W CTRL/STAT`: about 1.76 us idle.
- RP2350 `R CTRL/STAT data -> next decoded request`: about 0.25 us.

This boundary difference should be fixed or padded before high-speed work, but
it is not the first cause of the missing power ACK: `CTRL/STAT` already reads
`0x08000044` before that boundary.

## Interpretation

Replaying the captured hbprobe DP command values on RP2350 does not reproduce
hbprobe's `0xf8000040` result.

That means the remaining difference is not simply:

- `ABORT=0x1e` versus `0x1f`
- post-ABORT `RDBUFF`
- `CTRL/STAT=0x50000022` before `0x50000000`
- 1 MHz versus 10 MHz SWCLK

The hbprobe capture may have been taken while H750 debug power was already up,
because it does not include an initial `CTRL/STAT` read before the power-up
write. A live comparison must record initial `CTRL/STAT` before any power
request.

## Next plan

1. Add or run a live hbprobe/OpenOCD check that reads initial `CTRL/STAT`, then
   performs the same power-up writes and reads it again.
2. Add an RP2350 diagnostic variant that releases NRST as Hi-Z instead of
   push-pull high, then replays the same DP sequence. This isolates reset-line
   ownership from DP power-up.
3. Add a conservative read-to-write gap option in RP2350 DP diagnostics, then
   recapture to make sigrok decode `R CTRL/STAT -> W CTRL/STAT` cleanly.
4. Only after `CTRL/STAT` reaches `0xf8000040`, fold the working sequence into
   `swd_memap_init_once()` and resume reset-halt, HSI->480 MHz init, and SRAM
   burst benchmark.
