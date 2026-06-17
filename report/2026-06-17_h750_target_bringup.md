# RP2350 SWD STM32H750 target bring-up

Date: 2026-06-17

## Change

- Added a STM32H750VBT6 target profile selected by HID `target_id=2`.
- Made `h750` the default target in the Python HID helpers while keeping `--target l452`.
- Added H750 reset-halt and clock init code based on the local OpenOCD H7 sequence:
  - HSI64 source.
  - PLL1 system clock at 192 MHz.
  - AXI SRAM benchmark base `0x24001000`.
  - H7 DBGMCU base `0x5c001000`.
- Kept the existing L452 profile available as `target_id=1`.

## Verification

Firmware was rebuilt and USB-flashed with:

```powershell
.\build_flash.ps1 -Board pico2 -Uf2Family auto
```

H750 identity and clock checks from the log:

```text
dp_id=0x6ba02477 ap_idr=0x84770001
cpuid=0x411fc271 dbgmcu_id=0x10036450
clock ok HSI64->PLL1 192MHz rcc_cr=0x03004025 rcc_cfgr=0x1000001b flash_acr=0x00000034
```

Final retained firmware results:

| Mode | SWD freq | Result | Throughput | Notes |
| --- | ---: | --- | ---: | --- |
| read-only | 12 MHz | PASS | 813.5 KiB/s | 126 words, `rd_ch=126`, no parity/protocol errors |
| write-only | 45 MHz | PASS | 2660.5 KiB/s | 126 words, AP flush at connect clock |

The 13 MHz read-only boundary is not stable on the current H750 setup. Runs failed after a variable number of AP read transfers. Representative failure:

```text
13000000 Hz mode=read: ok=0 read=225 us ack_ok=27 wait=1 proto=2 parity=0 rd_phase=7 rd_x=27 ap_ack=0x02
```

Logic capture and sigrok decode for the 13 MHz failure:

```text
capture/h750_read_13mhz_fail_100m_sync_ch6_ch7_ch15.sr
capture/h750_read_13mhz_fail_100m_sync_swd_pd.txt
```

Important decode points:

- The high-speed run was continuous: about 1251 SWCLK rising edges in 95.21 us.
- Median high-speed rising-edge spacing was 80 ns at 100 MHz capture resolution, matching the requested 13 MHz burst within LA quantization.
- This corresponds to about 27 read transfers before failure.
- The last high-speed transaction decoded as `R APc` followed by `NOREPLY`, then the firmware recovery sequence produced line reset and ABORT traffic.

This points to read-direction ACK/data timing or signal integrity on target-to-probe SWDIO, not a software gap between burst transfers.

## Experiments Not Retained

- Tried 5-cycle read data/parity sampling. It failed earlier than the current 6-cycle read path and was reverted.
- Tried 4 mA slow GPIO drive. It did not improve H750 read stability at 13 MHz and was reverted to 12 mA fast.

## Next Plan

1. Fix the marker path: CH15 currently shows narrow crosstalk-like pulses instead of the intended 3 us firmware marker, so captures should not rely on CH15 until wiring or firmware marker ownership is corrected.
2. Add a read-burst diagnostic mode that stops exactly after N AP reads and exposes the sampled ACK/data/parity words, so the failing transfer can be inspected without relying only on sigrok resync.
3. Tune the PIO read ACK path separately from data sampling. The failure is currently `NOREPLY`/ACK-side at the boundary, while write-only remains strong.
4. After read ACK is stable above 13 MHz, rerun H750 read sweep and then revisit the 20-25 MHz goal.
