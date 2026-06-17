# probe-rp2350-io

This project is a local benchmark for RP2350-generated SWD timing and high-speed
SWD memory-access experiments. It does not implement full CMSIS-DAP or DAPLink.
The current firmware focuses on native RP2350 PIO/DMA SWD transactions, target
clock bring-up, and SRAM read/write throughput tests.

`pio/swd_pio.pio` is compiled by the Pico SDK `pioasm` flow. `build.ps1`
automatically enters an installed Visual Studio BuildTools developer
environment when needed so host-side `pioasm` can be built.

## Wiring

- RP2350 `IO21` -> target `SWDIO`
- RP2350 `IO22` -> target `SWCLK`
- RP2350 `IO27` -> target `NRST`
- RP2350 `IO26` -> target `NRST` through 1 kOhm pull-up assist
- RP2350 `IO16` -> optional logic-analyzer marker `CH15`
- RP2350 `GND` -> target `GND`

The current logic-analyzer convention is `CH6=SWCLK`, `CH7=SWDIO`, and
`CH15=IO16 marker`.

## Build

```powershell
cd G:\agent_test_project\daplinkv2_hw\code\probe-rp2350-io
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
cd G:\agent_test_project\daplinkv2_hw\code\probe-rp2350-io
.\build_flash.ps1 -Board pico2
```

Equivalent Python entry:

```powershell
python .\scripts\build_flash.py rp2350
```

For the first flash from unrelated firmware, put the RP2350 in BOOTSEL mode
manually once, then run the same command.

For the current 5-cycle high-speed read transaction build:

```powershell
.\build_flash.ps1 -Board pico2 -DebugMarker -Read5Cyc
```

## Output

Open the RP2350 USB serial port at 115200 baud, then run the host-side HID
runner:

```powershell
python .\tools\run_swd_single_hid.py --target h750 --mode read --swd-freq 30MHz --connect-freq 8MHz --timeout 45
```

The benchmark output includes effective PIO clock rates, ACK/parity counters,
first verify mismatch details, and SRAM read/write timing.
