# H750 1MHz initialization failure analysis

## Summary

Power-cycling the STM32H750 target did not fix the 1MHz initialization failure. The failure is not in the HSI/PLL register sequence. The link fails earlier, during reset-halt / MEM-AP access, with illegal SWD ACK values.

## Evidence

Before this step, the generic read-data PIO clock duty had already been fixed to about 50%, but reset-halt still ended with:

```text
last_swd ack=0x07 data=0x23000042
swd_stats ... proto=477/1934
```

`0x07` is not a valid SWD ACK. Valid ACK values are OK `0x01`, WAIT `0x02`, and FAULT `0x04`. This means the probe is seeing a protocol-level turnaround/ACK problem, not a target-reported WAIT/FAULT.

The remaining request/ACK PIO path still had a 4-cycle ACK loop with 3 low cycles and 1 high cycle. That kept the ACK SWCLK high phase near 25%, even though the data-read loop had already been fixed.

After changing the request/ACK loop to 2 low + 2 high, reset-halt progressed further and once read:

```text
reset-halt ok method=4 cpuid=0x411fc271
MEM-AP ready dp_id=0x6ba02477 ap_idr=0x00000000
read DBGMCU_ID ... ack=0x07 data=0x5c001000
```

This moved the failure from initial attach to the AP memory access sequence. At 100kHz, AP IDR could be read correctly:

```text
MEM-AP ready dp_id=0x6ba02477 ap_idr=0x84770001
read DBGMCU_ID ... ack=0x07 data=0x5c001000
```

That narrows the failure to AP writes used by memory access, especially the `CSW -> TAR` sequence, not to H750 register addresses or PLL parameters.

The logic decode of `capture/h750_100khz_ap_tar_fail_ch2_ch6_ch7_ch15.sr` showed normal DP access and valid H750 IDs before illegal ACKs appeared:

```text
DP IDCODE  ack=0x1 data=0x6ba02477
DP CTRL    ack=0x1 data=0xf8000040
AP IDR     ack=0x1 data=0x84770001
DP RDBUFF  ack=0x1 data=0x84770001
...
illegal ACK values 0x6/0x7 appear during later AP/DP accesses
```

## Changes Made

- Changed `swd_req_ack` ACK sampling loop to 2 low + 2 high cycles. The requested SWD frequency remains unchanged because the loop is still 4 PIO cycles per bit.
- Changed DP ABORT clear from `0x1e` to `0x1f`, adding `DAPABORT` in line with OpenOCD's stalled-AP recovery path.
- Added AP IDR validation so `0x00000000` / `0xffffffff` are not accepted as a ready MEM-AP.
- Added bounded MEM-AP init retry and shortened DP power-up polling so failures return quickly.
- Tightened H750 reset-halt success: a halted DHCSR alone is no longer enough; the probe must also read a nonzero CPUID after recovery.

## Verification

Build passed:

```text
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```

USB auto flash passed:

```text
powershell -NoProfile -ExecutionPolicy Bypass -File .\build_flash.ps1 -SkipBuild
```

100kHz after the fix now fails cleanly instead of continuing with a broken AP state:

```text
reset-halt failed ... cpuid=0x00000000
last_swd ack=0x07 data=0x23000042
swd_stats ok=3420 wait=0 fault=0 proto=528 parity=0
```

1MHz reproduces the same root failure:

```text
reset-halt failed ... dhcsr_after_reset=0x02030003
last_swd ack=0x07
swd_stats ok=3608 wait=1 fault=0 proto=542 parity=0
```

## Current Diagnosis

The target can be reached at DP level and sometimes through AP IDR / CPUID, but AP memory transactions become unstable and produce illegal ACK values. This is why power-cycling does not solve the 1MHz initialization: the current probe sequence can enter a bad AP/SWD state before PLL initialization starts.

The most likely remaining cause is the real-target write transaction boundary around:

```text
request -> ACK -> write turnaround -> WDATA/parity -> idle -> next request
```

The fake-target write selftest passed, but the real H750 shows illegal ACKs after AP writes. The next debug step should capture the first failing real-target `AP_CSW -> AP_TAR` window with CH6/CH7 and inspect whether SWDIO is released/driven correctly during the ACK and post-WDATA idle periods.

## Next Plan

1. Add a focused diagnostic command that performs only `line reset -> DP IDCODE -> ABORT -> CTRL/STAT -> AP IDR -> AP_CSW -> AP_TAR` and stops at the first illegal ACK.
2. Drive IO16/CH15 around each phase (`request_ack`, `turnaround_to_host`, `wdata`, `idle`) so the failing window is easy to find in LA captures.
3. Decode that focused capture and compare host SWDIO direction/timing against the DAPLink bitbang reference.
4. Fix the write transaction boundary, then rerun 100kHz and 1MHz H750 init before returning to the 480MHz clock and high-speed SRAM write/read benchmarks.
