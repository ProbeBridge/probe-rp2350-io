# H750 reference compare and DP power-up check

## Goal

Compare the H750 initialization behavior in `openocd-hb`, local Keil packs, and
`code/hbprobe`, then explain the current RP2350 H750 connect failure.

## Reference findings

- `G:\daplink_hs\openocd-hb\tcl\target\stm32h7x.cfg` uses 4 MHz adapter speed
  after reset and notes that STM32H7 does not support `connect_assert_srst`
  in the default AP0 path because AXI access is unavailable while SRST is
  asserted.
- OpenOCD ADIv5 power-up writes `DP_CTRL_STAT = 0x50000022`, reads once,
  then writes `0x50000000` and polls for `CDBGPWRUPACK`. This matches the
  diagnostic variants already added to the RP2350 firmware.
- `code\hbprobe\tools\hbprobe_bulk.py` initializes SWD with:
  `DAP_Connect(SWD)`, `DAP_SWJ_CLOCK`, 64 one bits, `0x9e 0xe7`, 64 one bits,
  8 zero bits, `DAP_SWD_CONFIGURE(0)`, and `DAP_TRANSFER_CONFIGURE` with
  idle cycles 0 and retry count 64.
- hbprobe's vendor SWD benchmark loops `SWD_TransferFast()` after that standard
  CMSIS-DAP initialization. It does not contain an H750-specific DP power-up
  workaround in firmware.
- The Keil `STM32H750_FMC` flash algorithm source configures PLL from HSE and
  FMC after the debugger has already connected and downloaded code to target
  RAM. It is useful for later clock/FMC comparison but not for the present DP
  power-up failure. It also assumes HSE, while this target should use HSI.

## Firmware change

Aligned RP2350 line reset with hbprobe/CMSIS-DAP by changing
`swd_line_reset()` from 51 one bits to 64 one bits.

## Verification

Built and flashed:

```powershell
.\build_flash.ps1 -Board pico2
```

DP-only diagnostic after the change:

```powershell
python .\tools\run_swd_single_hid.py --mode diag --swd-freq 1MHz --tar-addr 0xffffffff --timeout 20
```

Result:

- `DP_IDCODE = 0x6ba02477`, ACK OK.
- `DP_ABORT`, `DP_SELECT=0`, and `DP_CTRL_STAT` write all ACK OK.
- `DP_CTRL_STAT` reads remain `0x08000040`; `CDBGPWRUPACK` is still missing.

AP diagnostic after the change:

```powershell
python .\tools\run_swd_single_hid.py --mode diag --swd-freq 1MHz --tar-addr 0x24001000 --timeout 20
```

Result:

- AP access is still not reliable after missing DP power ACK.
- `AP_CSW_NOINC` can ACK OK, but `AP_TAR` returns protocol ACK `0x07`.

Low-frequency benchmark check:

```powershell
python .\tools\run_swd_single_hid.py --mode write --swd-freq 8MHz --connect-freq 100kHz --timeout 35
```

Result: reset-halt still fails before SRAM benchmark.

Logic capture on `CH2=NRST`, `CH6=SWCLK`, `CH7=SWDIO` during DP-only diag:

- `CH2` stayed high for all 500885 exported samples.
- `CH6` and `CH7` toggled normally.
- The current failure is not caused by RP2350 driving NRST low or adding NRST
  glitches during the DP diagnostic.

## Analysis

The current target state differs from the earlier successful H750 logs, where
RP2350 reached:

```text
MEM-AP ready dp_id=0x6ba02477 ap_idr=0x84770001 ctrl=0xf8000040 errors=0
```

Now the same DP power-up sequence reads:

```text
ctrl=0x08000040
```

That means DP IDCODE and DP writes are physically valid, but debug/system power
ACK bits are not coming up. Since hbprobe does not use a hidden H750-specific
DP sequence, the likely difference is target/external state: another probe
holding or disturbing debug state, target debug domain/reset state, option
security, or board power/reset wiring after the H750/L452 swap.

## Next plan

1. Run the same H750 through OpenOCD or hbprobe immediately before RP2350 and
   compare the first `CTRL/STAT` value. If it becomes `0xf8000040`, the issue is
   target state or probe interaction, not RP2350 SWD timing.
2. Add a RP2350 diagnostic that only reads `CTRL/STAT` before any write, then
   after `0x50000022` and `0x50000000`, so we can compare exactly against
   OpenOCD's ADIv5 sequence.
3. If OpenOCD/hbprobe succeeds while RP2350 still reads `0x08000040`, capture
   both first-connect sequences on CH2/CH6/CH7 and compare line reset,
   JTAG-to-SWD, DP ABORT, SELECT, and CTRL/STAT timing.
4. After DP power-up returns `0xf8000040` again, resume the original final goal:
   initialize H750 from HSI to 480 MHz, then benchmark write/read SRAM burst
   limits at increasing SWD frequencies.
