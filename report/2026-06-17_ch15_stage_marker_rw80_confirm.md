# CH15 stage marker and 80 MHz RW confirmation

Date: 2026-06-17

## Change

Added coarse CH15/IO16 marker toggles around the high-level benchmark stages:

- before target initialization
- after target initialization
- after timed write burst
- after timed read burst

The marker reset/toggle is placed after `swd_host_init()` so the first
pre-initialization edge is not cleared by GPIO/PIO setup.

For SRAM benchmark modes:

- `rw`: toggles after the timed write block and after the timed read block
- `write`: toggles after the timed write-only data burst
- `read`: toggles after the timed read-only data burst

The read-only preload write is intentionally not marked as a write benchmark
event.

## Build and flash

Built and flashed with the existing RP2350 USB auto-flash flow:

```powershell
.\build_flash.ps1 -Board pico2 -DebugMarker
```

The build succeeded and the UF2 was flashed to the RP2350.

## 80 MHz read-write confirmation

Command:

```powershell
python .\tools\run_swd_single_hid.py --target h750 --mode rw --swd-freq 80MHz --connect-freq 100kHz --timeout 45 --output capture\swd_h750_rw_80mhz_marker_confirm.log
```

Result:

```text
80000000 Hz (80.000 MHz) mode=rw:
ok=0
words=126
write=41 us
read=0 us
xfer_err=1
ack_ok=0
proto=1
last_ack=0x03
ap_ack=0x03
```

Interpretation:

The `rw 80MHz` command does enter the SRAM benchmark, but it fails during the
first write burst. Because the write fails, the read phase is never started.
This explains captures that appear to contain only initialization traffic: the
post-initialization 80 MHz write burst is very short, about 41 us in this run,
and the benchmark exits before any read burst can occur.

## Next plan

1. Capture `rw 80MHz` with CH6/CH7/CH15 and a trigger on the post-init CH15
   edge to catch the short failing write burst.
2. Use `write 80MHz` separately to compare the successful and failing write
   patterns, because write-only can pass at frequencies where the combined RW
   path fails due to setup/flush/read path differences.
3. For combined RW testing, use a frequency below the read path limit first
   (`24MHz` or `26MHz`) to verify that all four CH15 stage edges are visible.

