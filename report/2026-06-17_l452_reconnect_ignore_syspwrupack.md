# 2026-06-17 STM32L452 reconnect and MEM-AP power-up fix

## Summary

After reconnecting the STM32L452RE target to `IO21` SWDIO, `IO22` SWCLK, and `IO27` NRST, low-speed SWD physical communication was confirmed. The initial failure was not a turnaround or request-format problem.

The failing condition was MEM-AP initialization waiting for both `CDBGPWRUPACK` and `CSYSPWRUPACK`. The target consistently returned `CTRL/STAT=0x20000000`, meaning `CDBGPWRUPACK` was set but `CSYSPWRUPACK` was not.

OpenOCD has an equivalent compatibility mode, `-ignore-syspwrupack`, for devices that do not set `CSYSPWRUPACK` during initial DAP examination. The firmware now accepts `CDBGPWRUPACK` as sufficient for this STM32L452 path while still requesting both power domains.

## Evidence Before Fix

Command:

```powershell
python .\tools\run_swd_single_hid.py --swd-freq 1MHz --connect-freq 100kHz --timeout 30 --output capture/swd_l452_reconnect_1mhz_connect100k.log
```

Result:

```text
reset-halt failed
last_swd ack=0x07
```

LA decode while NRST was held low:

```text
DP IDCODE ack=0x1 data=0x2ba01477
DP ABORT ack=0x1 data=0x0000001e
DP CTRL/STAT write ack=0x1 data=0x50000000
DP CTRL/STAT read ack=0x1 data=0x20000000
```

LA decode after NRST release showed the same `0x20000000` value. SWD physical access was valid, but the strict `0xa0000000` power-ack condition never became true.

## Fix

Changed `swd_memap_init()` from waiting for:

```text
CDBGPWRUPACK | CSYSPWRUPACK = 0xa0000000
```

to waiting for:

```text
CDBGPWRUPACK = 0x20000000
```

The firmware still writes `CDBGPWRUPREQ | CSYSPWRUPREQ = 0x50000000`.

## Verification After Fix

Command:

```powershell
python .\tools\run_swd_single_hid.py --flash --debug-marker --swd-freq 1MHz --connect-freq 100kHz --timeout 30 --output capture/swd_l452_ignore_syspwr_1mhz_connect100k.log
```

Result:

```text
reset-halt ok method=3 cpuid=0x410fc241 dhcsr=0x02030003
MEM-AP ready dp_id=0x2ba01477 ap_idr=0x24770011 ctrl=0xf0000040 errors=0
read CPUID ok=1 value=0x410fc241
write SRAM readback=0x12345678
clock ok HSI16->PLL 80MHz rcc_cr=0x03000563 rcc_cfgr=0x0000000f flash_acr=0x00000704
```

The remaining benchmark failure is now isolated to the read-burst fast path:

```text
1 MHz: write=6866 us, read=2312 us, ok=0
rd_phase=3 rd_x=44 ap_ack=0x02
```

At 100 kHz the same class of read-burst WAIT appears earlier:

```text
rd_phase=3 rd_x=4 ap_ack=0x02
```

## Conclusion

The STM32L452RE real target is now reachable and can be halted, initialized, clocked to 80 MHz from HSI16+PLL, and accessed through MEM-AP. The next task is read-burst WAIT recovery and then separating write/read benchmark reporting.

## Next Plan

1. Make read-burst fallback robust when the PIO fast path sees ACK WAIT.
2. Keep write burst and read burst benchmark results separate.
3. Re-run frequency sweep after read fallback is stable.
