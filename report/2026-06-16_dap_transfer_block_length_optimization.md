# RP2350 SWD DAP TransferBlock Length Optimization

## Goal

Optimize the RP2350 SWD SRAM benchmark around one CMSIS-DAP transfer block worth of work. The intended product path is that the host sends multiple DAP transfer blocks to the RP2350 over SPI, then the RP2350 executes them asynchronously and returns the collected result.

## DAPLink Reference

The DAPLink `DAP_SWD_TransferBlock()` path uses a 16-bit transfer count. For a 512-byte CMSIS-DAP packet:

- Write block request cost is 5 bytes of header/request plus 4 bytes per word, so the single-packet maximum is 126 words.
- Read block response cost is 4 bytes of response header/status plus 4 bytes per word, so the single-packet maximum is 127 words.

The benchmark now uses 126 words as the default single test length so both write and read phases fit a single host block boundary. The read fast path still supports 127 words.

## Code Changes

- Added shared DAP packet constants in `src/swd_host.h`.
- Increased PIO2 read burst DMA capacity to 127 words.
- Moved the PIO2 read raw DMA buffer out of the stack into static storage.
- Split MEM-AP burst chunk limits:
  - write burst: 126 words
  - read burst: 127 words
- Changed the benchmark sweep word count from 64 to 126 words.
- Added startup log output for DAP TransferBlock write/read/benchmark word limits.
- Reduced the STM32L452 reset-release wait from 5 ms to 100 us so under-reset attach starts earlier.

## Verification

Build passed:

```text
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1 -Board pico2 -Uf2Family auto
```

Final flash/run command:

```text
python .\tools\run_swd_single_hid.py --flash --swd-freq 8MHz --connect-freq 500kHz --timeout 65 --output capture\swd_dap_block_126_final_8mhz.log
```

The final firmware printed the expected block sizing:

```text
DAP TransferBlock max write=126 words read=127 words bench=126 words
```

The run did not reach the SRAM benchmark because reset-halt currently fails before MEM-AP access:

```text
reset-halt failed ... cpuid=0x00000000
swd_stats ok=838 wait=0 fault=0 proto=217 parity=0
```

Control runs with the old 64-word sizing also failed at reset-halt, and a GPIO reference backend at 100 kHz also failed before benchmark. That points to the current target/SWD link state rather than the DAP block length change.

NRST/SWD capture confirmed NRST is driven low for about 10 ms and released. The old firmware waited about 5 ms after release before the first post-release SWD access; this is why the reset-release wait was reduced.

## Current Blocker

The target currently does not provide a stable DP/MEM-AP attach during reset-halt. Until that is recovered, the 126/127-word block benchmark cannot produce valid throughput numbers.

Recommended next verification after SWD attach is recovered:

```text
python .\tools\run_swd_single_hid.py --flash --swd-freq 8MHz --connect-freq 500kHz --timeout 65 --output capture\swd_dap_block_126_8mhz_pass.log
python .\tools\run_swd_bench_hid.py --timeout 120 --output capture\swd_dap_block_126_sweep.log
```
