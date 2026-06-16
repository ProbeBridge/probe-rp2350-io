# RP2350 PIO SWD benchmark

This project is a local benchmark for RP2350-generated SWD timing. It does not
implement CMSIS-DAP or DAPLink. The firmware reads the target DP IDCODE/DPIDR
and sweeps SWCLK to estimate the maximum stable SWD transaction rate.

`pio/swd_pio.pio` is compiled by the Pico SDK `pioasm` flow. `build.ps1`
automatically enters an installed Visual Studio BuildTools developer
environment when needed so host-side `pioasm` can be built.

## Wiring

- RP2350 `IO28` -> target `SWDIO`
- RP2350 `IO22` -> target `SWCLK`
- RP2350 `GND` -> target `GND`

The first version does not drive target reset. Power and voltage-level
compatibility must be handled by the test setup.

## Build

```powershell
cd G:\agent_test_project\daplinkv2_hw\code\RP2350
.\build.ps1 -Board pico2
```

The UF2 is generated at:

```text
build\pico2\rp2350_swd_bench.uf2
```

## USB auto flash

The firmware and flash flow are derived from the RP2350 `i2c_repeater` project
under `G:\agent_test_project\rpi_pico`. It uses the same CDC + HID boot
interface (`VID=0xCAFE`, `PID=0x4004`) and the same
`skill\pico-i2c-bridge\scripts\enter_usb_boot.py` /
`flash_rp2350.py` path. After this firmware is on the board, subsequent builds
can enter BOOTSEL and copy the UF2 automatically:

```powershell
cd G:\agent_test_project\daplinkv2_hw\code\RP2350
.\build_flash.ps1 -Board pico2
```

Equivalent Python entry:

```powershell
python .\scripts\build_flash.py rp2350
```

For the first flash from unrelated firmware, put the RP2350 in BOOTSEL mode
manually once, then run the same command.

## Output

Open the RP2350 USB serial port at 115200 baud. The firmware prints one line
per SWCLK point:

```text
20 MHz: IDCODE=0x2ba01477 reads=12345 in 300 ms, 41150.0 reads/s, wait=0 fault=0 bad=0 parity=0
```

The highest usable SWD speed is the fastest line that keeps `bad=0` and
`parity=0` with a stable IDCODE.
