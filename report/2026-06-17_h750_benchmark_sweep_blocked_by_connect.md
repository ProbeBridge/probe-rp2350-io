# H750 benchmark sweep blocked by connect failure

## Request

Run the benchmark directly and only capture waveform after an error.

## Sweep

Ran H750 write-only benchmark requests without rebuilding or flashing:

```powershell
python .\tools\run_swd_single_hid.py --target h750 --mode write --swd-freq <freq> --connect-freq 1MHz --timeout 45
```

Requested benchmark frequencies:

```text
100kHz, 500kHz, 1MHz, 2MHz, 4MHz, 8MHz, 12MHz, 16MHz, 20MHz, 24MHz, 30MHz, 40MHz
```

## Result

No timed SRAM benchmark ran at any requested frequency. Every run failed before clock init and before the timed AP DRW write burst:

```text
reset-halt failed method=4 cpuid=0x00000000
last_swd ack=0x07 data=0x00000000 parity=0/0
```

The requested benchmark frequency did not matter because the failing phase used the fixed `--connect-freq 1MHz` reset-halt path.

Representative logs:

```text
capture/swd_h750_write_sweep_100khz.log
capture/swd_h750_write_sweep_1mhz.log
capture/swd_h750_write_sweep_20mhz.log
capture/swd_h750_write_sweep_40mhz.log
```

## Capture

Captured the first failing benchmark run at 1MHz connect:

```text
capture/h750_bench_fail_1mhz_ch2_ch6_ch7.sr
capture/h750_bench_fail_1mhz_decode.csv
capture/swd_h750_bench_fail_1mhz_capture.log
```

Decode excerpt:

```text
DP IDCODE      ack=0x1 data=0x6ba02477
DP ABORT       ack=0x1 data=0x0000001f
DP CTRL/STAT W ack=0x1 data=0x50000000
DP CTRL/STAT R ack=0x1 data=0x08000040
DP IDCODE      ack=0x7
DP IDCODE      ack=0x0
DP CTRL/STAT R ack=0x1 data=0x08000040
...
DP CTRL/STAT R ack=0x1 data=0x08000040 repeated
```

## Interpretation

This run does not establish a MHz upper limit for H750 SRAM write/read bursts. The blocker is earlier:

- DP IDCODE is readable, so SWD physical attach is not completely dead.
- `CTRL/STAT` remains `0x08000040` after writing `0x50000000`.
- `CDBGPWRUPACK` is not set.
- Illegal ACKs appear during the repeated reset-halt / power-up sequence.
- The firmware never reaches target clock init or timed SRAM benchmark.

So the current practical benchmark limit is `not reached`; connect/reset-halt must be fixed first.

## Next Plan

1. Use the shorter `--mode diag` command rather than full benchmark while debugging this failure.
2. Capture `DP_CTRL_WRITE -> DP_CTRL_READ -> first illegal ACK` with CH6/CH7.
3. Determine whether `CTRL/STAT=0x08000040` is a target debug-power state issue or a protocol recovery issue caused by an earlier illegal ACK.
4. Once 1MHz connect reliably reaches `reset-halt ok` and `MEM-AP ready ap_idr=0x84770001`, rerun the same benchmark sweep to find the real write/read MHz ceiling.
