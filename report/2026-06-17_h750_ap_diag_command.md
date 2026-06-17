# H750 AP transaction diagnostic command

## Change

Added HID command `0x25` and `--mode diag` in `tools/run_swd_single_hid.py`.

The diagnostic runs a minimal SWD sequence without reset-halt, PLL setup, or SRAM benchmark:

```text
JTAG-to-SWD
DP IDCODE
DP ABORT = 0x1f
DP CTRL/STAT write = 0x50000000
DP CTRL/STAT read
DP SELECT = 0
AP IDR read
AP CSW = 0x23000042
AP TAR = requested address
```

Use:

```powershell
python .\tools\run_swd_single_hid.py --mode diag --swd-freq 1MHz --tar-addr 0xE000ED00 --timeout 20
```

The second HID 32-bit argument is reused as `tar_addr` only for this diagnostic mode.

## Verification

Build, USB auto-flash, and diagnostic run passed:

```text
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File .\build_flash.ps1 -SkipBuild
python .\tools\run_swd_single_hid.py --mode diag --swd-freq 1MHz --tar-addr 0xE000ED00 --timeout 20 --output capture\swd_h750_ap_diag_1mhz_final.log
```

Observed 1MHz result:

```text
diag[0] DP_IDCODE      ok=1 ack=0x01 value=0x6ba02477
diag[1] DP_ABORT_1F    ok=1 ack=0x01 value=0x0000001f
diag[2] DP_CTRL_WRITE  ok=1 ack=0x01 value=0x50000000
diag[3] DP_CTRL_READ   ok=0 ack=0x01 value=0x08000040
diag[4] DP_SELECT_0    ok=1 ack=0x01 value=0x00000000
diag[5] AP_IDR         ok=0 ack=0x01 value=0x02030003
diag[6] AP_CSW_NOINC   ok=1 ack=0x01 value=0x23000042
diag[7] AP_TAR         ok=0 ack=0x07 value=0xe000ed00
diag_stats ok=10 wait=0 fault=0 proto=1 parity=0
```

Interpretation:

- DP physical access is working: IDCODE is stable at `0x6ba02477`.
- The DP power-up write ACKs OK, but `CTRL/STAT` reads `0x08000040`; `CDBGPWRUPACK` is not set.
- The `AP_IDR` result `0x02030003` is not a valid known MEM-AP IDR for the current targets. It matches stale debug-register data, so it is now marked `ok=0`.
- The first focused AP write (`AP_CSW`) ACKs OK.
- The next AP write (`AP_TAR`) returns illegal ACK `0x07`.

This confirms the 1MHz initialization failure is already present in the minimal AP transaction sequence, before reset-halt, clock init, or SRAM benchmark logic.

## Capture Attempt

An attempted Kingst capture for the same diagnostic failed because sigrok could not open the device:

```text
LIBUSB_ERROR_ACCESS
Cannot communicate to MCU firmware
```

No capture file from that attempt should be used as evidence.

## Next Plan

1. Re-run the same `--mode diag` command while the analyzer is available, capturing CH6 SWCLK and CH7 SWDIO.
2. Decode only the window from `AP_CSW_NOINC` to `AP_TAR`.
3. Check whether `AP_TAR` ACK bits are truly all high on the wire, or whether the probe samples the wrong turnaround bit.
4. If the line is all high, investigate why `CTRL/STAT` remains `0x08000040` after `CDBGPWRUPREQ | CSYSPWRUPREQ`.
5. If the line is not all high, fix the PIO write-data/idle/next-request boundary.
