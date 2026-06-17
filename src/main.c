#include <stdio.h>

#include "hardware/clocks.h"
#include "pico/stdlib.h"
#include "stm32h750_target.h"
#include "stm32l452_target.h"
#include "swd_host.h"
#include "swd_memap.h"
#include "usb_hid_boot.h"

#define SWD_TARGET_AUTO 0u
#define SWD_TARGET_L452 1u
#define SWD_TARGET_H750 2u

typedef struct {
    uint32_t hz;
    uint32_t words;
} bench_point_t;

typedef struct {
    uint8_t command;
    uint8_t target_id;
    uint32_t benchmark_hz;
    uint32_t connect_hz;
    uint32_t repeat_count;
} swd_run_request_t;

typedef struct {
    uint8_t id;
    const char *name;
    const char *clock_name;
    uint32_t sram_base;
    bool (*reset_halt)(stm32l452_init_t *result);
    bool (*init_clock)(stm32l452_init_t *result);
} target_profile_t;

#define HID_CMD_START_TEST 0x20u
#define HID_CMD_TURNAROUND_TEST 0x21u
#define HID_CMD_FAKE_ACK_WRITE_TEST 0x22u
#define HID_CMD_WRITE_BENCH_TEST 0x23u
#define HID_CMD_READ_BENCH_TEST 0x24u
#define HID_CMD_AP_DIAG_TEST 0x25u
#define SWD_CONNECT_HZ (1000u * 1000u)
#define SWD_TURNAROUND_TEST_HZ (1000u * 1000u)
#define SWD_TURNAROUND_TEST_REPEAT 16u
#define SWD_FAKE_ACK_WRITE_TEST_HZ (1000u * 1000u)
#define SWD_FAKE_ACK_WRITE_TEST_REPEAT 8u
#define SWD_FAKE_ACK_WRITE_TEST_DATA 0xa5a55a5au
#define DEFAULT_SINGLE_WORDS SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX

static const bench_point_t bench_points[] = {
    {1000u * 1000u, SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX},
    {2000u * 1000u, SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX},
    {4000u * 1000u, SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX},
    {8000u * 1000u, SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX},
    {10000u * 1000u, SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX},
    {12000u * 1000u, SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX},
    {14000u * 1000u, SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX},
    {15000u * 1000u, SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX},
    {16000u * 1000u, SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX},
    {17000u * 1000u, SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX},
    {18000u * 1000u, SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX},
    {20000u * 1000u, SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX},
    {22000u * 1000u, SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX},
    {24000u * 1000u, SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX},
    {30000u * 1000u, SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX},
    {40000u * 1000u, SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX},
    {50000u * 1000u, SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX},
};

static const target_profile_t target_l452 = {
    .id = SWD_TARGET_L452,
    .name = "STM32L452RE",
    .clock_name = "HSI16->PLL 80MHz",
    .sram_base = 0x20001000u,
    .reset_halt = stm32l452_reset_halt_core,
    .init_clock = stm32l452_init_hsi_pll_80mhz,
};

static const target_profile_t target_h750 = {
    .id = SWD_TARGET_H750,
    .name = "STM32H750VBT6",
    .clock_name = "HSI64->PLL1 480MHz",
    .sram_base = STM32H750_AXI_SRAM_BASE,
    .reset_halt = stm32h750_reset_halt_core,
    .init_clock = stm32h750_init_pll_480mhz,
};

static double kib_per_second(uint32_t bytes, uint32_t usec)
{
    if (!usec) {
        return 0.0;
    }
    return ((double)bytes * 1000000.0) / ((double)usec * 1024.0);
}

static const target_profile_t *select_target_profile(uint8_t target_id)
{
    if (target_id == SWD_TARGET_L452) {
        return &target_l452;
    }
    return &target_h750;
}

static uint32_t read_le32(const uint8_t *data)
{
    return (uint32_t)data[0] |
           ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) |
           ((uint32_t)data[3] << 24);
}

static const char *bench_mode_name(uint32_t mode)
{
    switch (mode) {
    case STM32L452_SRAM_BENCH_WRITE_ONLY:
        return "write";
    case STM32L452_SRAM_BENCH_READ_ONLY:
        return "read";
    default:
        return "rw";
    }
}

static void print_bench_result(stm32l452_sram_bench_t r)
{
    uint32_t bytes = r.words * 4u;
    swd_memap_debug_t mem_debug = swd_memap_debug_get();

    printf("%lu Hz (%.3f MHz) mode=%s: ok=%u words=%lu write=%lu us %.1f KiB/s read=%lu us %.1f KiB/s verify_err=%lu bad_i=%lu bad_exp=0x%08lx bad_got=0x%08lx xfer_err=%lu ack_ok=%lu wait=%lu fault=%lu proto=%lu parity=%lu last_ack=0x%02x last_data=0x%08lx p=%lu/%lu rd_phase=%lu rd_i=%lu rd_ch=%lu rd_x=%lu rd_wait=%lu ap_ack=0x%02x\n",
           (unsigned long)r.swclk_hz,
           (double)r.swclk_hz / 1000000.0,
           bench_mode_name(r.mode),
           r.ok ? 1u : 0u,
           (unsigned long)r.words,
           (unsigned long)r.write_us,
           kib_per_second(bytes, r.write_us),
           (unsigned long)r.read_us,
           kib_per_second(bytes, r.read_us),
           (unsigned long)r.verify_errors,
           (unsigned long)r.first_bad_index,
           (unsigned long)r.first_bad_expected,
           (unsigned long)r.first_bad_actual,
           (unsigned long)r.transfer_errors,
           (unsigned long)r.ack_ok,
           (unsigned long)r.ack_wait,
           (unsigned long)r.ack_fault,
           (unsigned long)r.ack_protocol,
           (unsigned long)r.parity_errors,
           r.last_ack,
           (unsigned long)r.last_data,
           (unsigned long)r.last_parity,
           (unsigned long)r.last_expected_parity,
           (unsigned long)mem_debug.read_phase,
           (unsigned long)mem_debug.read_index,
           (unsigned long)mem_debug.read_chunk,
           (unsigned long)mem_debug.read_transferred,
           (unsigned long)mem_debug.read_wait_count,
           mem_debug.last_ap_ack);
}

static void print_mem_read(const char *name, uint32_t addr)
{
    uint32_t value = 0;
    bool ok = swd_mem_read32(addr, &value);
    swd_debug_t debug = swd_debug_get();

    printf("read %-12s 0x%08lx ok=%u value=0x%08lx ack=0x%02x data=0x%08lx parity=%lu/%lu\n",
           name,
           (unsigned long)addr,
           ok ? 1u : 0u,
           (unsigned long)value,
           debug.ack,
           (unsigned long)debug.data,
           (unsigned long)debug.parity,
           (unsigned long)debug.expected_parity);
}

static void print_mem_write_read(const char *name, uint32_t addr, uint32_t value)
{
    uint32_t readback = 0;
    bool write_ok = swd_mem_write32(addr, value);
    swd_memap_debug_t write_debug = swd_memap_debug_get();
    bool read_ok = swd_mem_read32(addr, &readback);
    swd_debug_t debug = swd_debug_get();

    printf("write %-11s 0x%08lx value=0x%08lx write_ok=%u ap_addr=0x%02x ap_value=0x%08lx ap_ack=0x%02x flush_ack=0x%02x flush=0x%08lx read_ok=%u readback=0x%08lx ack=0x%02x\n",
           name,
           (unsigned long)addr,
           (unsigned long)value,
           write_ok ? 1u : 0u,
           write_debug.last_ap_addr,
           (unsigned long)write_debug.last_ap_value,
           write_debug.last_ap_ack,
           write_debug.last_flush_ack,
           (unsigned long)write_debug.last_flush_value,
           read_ok ? 1u : 0u,
           (unsigned long)readback,
           debug.ack);
}

static void print_target_probe_reads(const target_profile_t *target, uint32_t sram_base)
{
    if (target->id == SWD_TARGET_H750) {
        print_mem_read("DBGMCU_ID", 0x5c001000u);
        print_mem_read("CPUID", 0xe000ed00u);
        print_mem_read("DHCSR", 0xe000edf0u);
        print_mem_read("FLASH_ACR", 0x52002000u);
        print_mem_read("RCC_CR", 0x58024400u);
        print_mem_read("RCC_CFGR", 0x58024410u);
    } else {
        print_mem_read("DBGMCU", 0xe0042000u);
        print_mem_read("CPUID", 0xe000ed00u);
        print_mem_read("DHCSR", 0xe000edf0u);
        print_mem_read("FLASH_OPTR", 0x40022020u);
        print_mem_read("FLASH_SR", 0x40022010u);
    }
    print_mem_read("SRAM", sram_base);
}

static bool is_benchmark_command(uint8_t command)
{
    return command == HID_CMD_START_TEST ||
           command == HID_CMD_WRITE_BENCH_TEST ||
           command == HID_CMD_READ_BENCH_TEST;
}

static swd_run_request_t wait_for_start_command(void)
{
    uint8_t report[64];

    printf("\nREADY: open CDC, then send HID command 0x%02x RW bench, 0x%02x write bench, 0x%02x read bench, 0x%02x turnaround selftest, 0x%02x fake ACK write selftest, or 0x%02x AP diag\n",
           HID_CMD_START_TEST,
           HID_CMD_WRITE_BENCH_TEST,
           HID_CMD_READ_BENCH_TEST,
           HID_CMD_TURNAROUND_TEST,
           HID_CMD_FAKE_ACK_WRITE_TEST,
           HID_CMD_AP_DIAG_TEST);
    fflush(stdout);

    while (true) {
        uint16_t report_size = usb_hid_boot_take_app_report(report, sizeof(report));
        uint8_t command = report_size ? report[0] : 0;
        if (is_benchmark_command(command) ||
            command == HID_CMD_TURNAROUND_TEST ||
            command == HID_CMD_FAKE_ACK_WRITE_TEST ||
            command == HID_CMD_AP_DIAG_TEST) {
            uint32_t swd_hz = report_size >= 5 ? read_le32(&report[1]) : 0u;
            uint32_t connect_hz = report_size >= 9 ? read_le32(&report[5]) : 0u;
            uint8_t target_id = report_size >= 10 ? report[9] : SWD_TARGET_AUTO;

            if (command == HID_CMD_AP_DIAG_TEST) {
                if (!swd_hz) {
                    swd_hz = SWD_CONNECT_HZ;
                }
                if (!connect_hz) {
                    connect_hz = 0xe000ed00u;
                }
            } else if (is_benchmark_command(command)) {
                if (!connect_hz) {
                    connect_hz = SWD_CONNECT_HZ;
                }
            } else {
                if (!swd_hz) {
                    swd_hz = command == HID_CMD_TURNAROUND_TEST ?
                        SWD_TURNAROUND_TEST_HZ : SWD_FAKE_ACK_WRITE_TEST_HZ;
                }
                if (!connect_hz) {
                    connect_hz = command == HID_CMD_TURNAROUND_TEST ?
                        SWD_TURNAROUND_TEST_REPEAT : SWD_FAKE_ACK_WRITE_TEST_REPEAT;
                }
            }

            printf("START: HID command 0x%02x received swd_hz=%lu arg=%lu target=%u\n",
                   command,
                   (unsigned long)swd_hz,
                   (unsigned long)connect_hz,
                   target_id);
            fflush(stdout);
            return (swd_run_request_t){
                .command = command,
                .target_id = target_id,
                .benchmark_hz = swd_hz,
                .connect_hz = connect_hz,
                .repeat_count = connect_hz,
            };
        }
        if (command != 0) {
            printf("ignored HID command 0x%02x\n", command);
            fflush(stdout);
        }
        usb_hid_boot_task();
        sleep_ms(10);
    }
}

static stm32l452_sram_bench_t run_sram_benchmark_command(swd_run_request_t request,
                                                         uint32_t hz,
                                                         uint32_t base_addr,
                                                         uint32_t words)
{
    if (request.command == HID_CMD_WRITE_BENCH_TEST) {
        return stm32l452_sram_write_benchmark(hz, request.connect_hz, base_addr, words);
    }
    if (request.command == HID_CMD_READ_BENCH_TEST) {
        return stm32l452_sram_read_benchmark(hz, request.connect_hz, base_addr, words);
    }
    return stm32l452_sram_benchmark(hz, base_addr, words);
}

static void run_fake_ack_write_selftest(swd_run_request_t request)
{
    uint32_t hz = request.benchmark_hz ? request.benchmark_hz : SWD_FAKE_ACK_WRITE_TEST_HZ;
    uint32_t repeats = request.repeat_count ? request.repeat_count : SWD_FAKE_ACK_WRITE_TEST_REPEAT;
    uint32_t parity = 0;
    uint32_t fake_status = 0;
    uint8_t ack;

    printf("\nHB RP2350 SWD fake ACK write selftest\n");
    printf("SWDIO_HOST=IO%u SWDIO_FAKE_TARGET=IO%u SWCLK=IO%u backend=%s clk_sys=%lu Hz\n",
           SWDIO_PIN,
           SWDIO_TEST_PIN,
           SWCLK_PIN,
           swd_host_backend_name(),
           (unsigned long)clock_get_hz(clk_sys));
    printf("test_hz=%lu repeats=%lu fake_ack=0x01 write_data=0x%08lx\n",
           (unsigned long)hz,
           (unsigned long)repeats,
           (unsigned long)SWD_FAKE_ACK_WRITE_TEST_DATA);

    ack = swd_fake_ack_write_selftest(hz,
                                      repeats,
                                      SWD_FAKE_ACK_WRITE_TEST_DATA,
                                      &parity,
                                      &fake_status);
    printf("fake ACK write selftest done last_ack=0x%02x parity=%lu fake_status=0x%08lx result=%s\n",
           ack,
           (unsigned long)parity,
           (unsigned long)fake_status,
           ack == SWD_ACK_OK ? "ack-ok" : "ack-fail");
    printf("\nDone. Send HID command 0x%02x to repeat fake ACK write selftest.\n",
           HID_CMD_FAKE_ACK_WRITE_TEST);
    fflush(stdout);
}

static void run_turnaround_selftest(swd_run_request_t request)
{
    uint32_t hz = request.benchmark_hz ? request.benchmark_hz : SWD_TURNAROUND_TEST_HZ;
    uint32_t repeats = request.repeat_count ? request.repeat_count : SWD_TURNAROUND_TEST_REPEAT;
    uint8_t ack;

    printf("\nHB RP2350 SWD PIO turnaround selftest\n");
    printf("SWDIO_HOST=IO%u SWDIO_TEST_LOW=IO%u SWCLK=IO%u backend=%s clk_sys=%lu Hz\n",
           SWDIO_PIN,
           SWDIO_TEST_PIN,
           SWCLK_PIN,
           swd_host_backend_name(),
           (unsigned long)clock_get_hz(clk_sys));
    printf("test_hz=%lu repeats=%lu expected_ack_with_io20_low=0x00\n",
           (unsigned long)hz,
           (unsigned long)repeats);

    ack = swd_turnaround_selftest(hz, repeats);
    printf("turnaround selftest done last_ack=0x%02x result=%s\n",
           ack,
           ack == 0u ? "released" : "not-low");
    printf("\nDone. Send HID command 0x%02x to repeat turnaround selftest.\n",
           HID_CMD_TURNAROUND_TEST);
    fflush(stdout);
}

static void run_ap_diag_test(swd_run_request_t request)
{
    uint32_t hz = request.benchmark_hz ? request.benchmark_hz : request.connect_hz;
    uint32_t tar_addr = request.connect_hz ? request.connect_hz : 0xe000ed00u;
    swd_memap_diag_t diag = {0};

    printf("\nHB RP2350 SWD AP transaction diagnostic\n");
    printf("SWDIO=IO%u SWCLK=IO%u backend=%s clk_sys=%lu Hz\n",
           SWDIO_PIN,
           SWCLK_PIN,
           swd_host_backend_name(),
           (unsigned long)clock_get_hz(clk_sys));
    printf("diag_hz=%lu tar_addr=0x%08lx\n",
           (unsigned long)hz,
           (unsigned long)tar_addr);

    swd_host_init(hz);
    swd_memap_diag_ap_sequence(hz, tar_addr, &diag);

    for (uint32_t i = 0; i < diag.step_count; i++) {
        const swd_memap_diag_step_t *step = &diag.steps[i];
        printf("diag[%lu] %-14s ok=%u ack=0x%02x ap_ack=0x%02x value=0x%08lx swd_data=0x%08lx parity=%lu/%lu\n",
               (unsigned long)i,
               step->name,
               step->ok,
               step->ack,
               step->ap_ack,
               (unsigned long)step->value,
               (unsigned long)step->swd_data,
               (unsigned long)step->swd_parity,
               (unsigned long)step->swd_expected_parity);
    }
    {
        swd_stats_t stats = swd_stats_get();
        printf("diag_stats ok=%lu wait=%lu fault=%lu proto=%lu parity=%lu\n",
               (unsigned long)stats.ack_ok,
               (unsigned long)stats.ack_wait,
               (unsigned long)stats.ack_fault,
               (unsigned long)stats.ack_protocol,
               (unsigned long)stats.parity_errors);
    }
    printf("\nDone. Send HID command 0x%02x to repeat AP diag.\n",
           HID_CMD_AP_DIAG_TEST);
    fflush(stdout);
}

static uint32_t div_frac_milli(uint32_t div256)
{
    return ((div256 & 0xffu) * 1000u + 128u) / 256u;
}

static void print_div_hz(const char *name, uint32_t cycles, uint32_t div256, uint32_t hz)
{
    if (div256 == 0u) {
        printf(" %s cyc=%lu div=gpio eff=%luHz",
               name,
               (unsigned long)cycles,
               (unsigned long)hz);
        return;
    }

    printf(" %s cyc=%lu div=%lu.%03lu eff=%luHz",
           name,
           (unsigned long)cycles,
           (unsigned long)(div256 >> 8),
           (unsigned long)div_frac_milli(div256),
           (unsigned long)hz);
}

static void print_clock_info(const char *label, uint32_t requested_hz)
{
    swd_clock_info_t info;

    swd_host_calc_clock_info(requested_hz, &info);
    printf("swd_clock %s req=%luHz sys=%luHz\n",
           label,
           (unsigned long)info.requested_hz,
           (unsigned long)info.sys_hz);
    print_div_hz("tx", info.tx_cycles, info.tx_div256, info.tx_hz);
    print_div_hz("rx", info.rx_cycles, info.rx_div256, info.rx_hz);
    print_div_hz("reqack", info.reqack_cycles, info.reqack_div256, info.reqack_hz);
    printf("\n");
    print_div_hz("wdata", info.wdata_cycles, info.wdata_div256, info.wdata_hz);
    print_div_hz("rtxn", info.rtxn_cycles, info.rtxn_div256, info.rtxn_hz);
    printf("\n");
}

static void run_swd_benchmark(swd_run_request_t request)
{
    swd_memap_state_t memap = {0};
    stm32l452_init_t target = {0};
    const target_profile_t *profile = select_target_profile(request.target_id);
    const uint32_t sram_base = profile->sram_base;

    printf("\nHB RP2350 %s SWD SRAM benchmark\n", profile->name);
    printf("SWDIO=IO%u SWCLK=IO%u NRST_PP=IO%u NRST_PULL=IO%u backend=%s clk_sys=%lu Hz\n",
           SWDIO_PIN,
           SWCLK_PIN,
           NRST_PIN,
           NRST_PULL_PIN,
           swd_host_backend_name(),
           (unsigned long)clock_get_hz(clk_sys));
    printf("SWD connect=%lu Hz benchmark=%lu Hz\n",
           (unsigned long)request.connect_hz,
           (unsigned long)request.benchmark_hz);
    printf("target=%s target_id=%u sram_base=0x%08lx clock_init=%s\n",
           profile->name,
           profile->id,
           (unsigned long)sram_base,
           profile->clock_name);
    printf("benchmark mode=%s\n",
           request.command == HID_CMD_WRITE_BENCH_TEST ? "write-only" :
           request.command == HID_CMD_READ_BENCH_TEST ? "read-only" : "read-write");
    if (request.command == HID_CMD_READ_BENCH_TEST) {
        printf("read-only preload and CSW/TAR setup use connect clock %lu Hz outside timed burst\n",
               (unsigned long)request.connect_hz);
    } else if (request.command == HID_CMD_WRITE_BENCH_TEST) {
        printf("write-only CSW/TAR setup and AP flush use connect clock %lu Hz outside timed burst\n",
               (unsigned long)request.connect_hz);
    }
    printf("DAP TransferBlock max write=%lu words read=%lu words bench=%lu words\n",
           (unsigned long)SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX,
           (unsigned long)SWD_DAP_TRANSFER_BLOCK_READ_WORD_MAX,
           (unsigned long)DEFAULT_SINGLE_WORDS);

    swd_host_init(request.connect_hz);
    print_clock_info("connect", request.connect_hz);
    if (request.benchmark_hz) {
        print_clock_info("benchmark", request.benchmark_hz);
    }
    swd_debug_marker_reset();
    swd_debug_marker_toggle();

    if (!profile->reset_halt(&target)) {
        swd_debug_t debug = swd_debug_get();
        swd_stats_t stats = swd_stats_get();
        printf("reset-halt failed method=%lu cpuid=0x%08lx dbgmcu_id=0x%08lx dbgmcu_cr=0x%08lx dbgmcu_apb1_fz=0x%08lx dhcsr_before=0x%08lx dhcsr_debugen=0x%08lx dhcsr_after_reset=0x%08lx demcr=0x%08lx demcr_post=0x%08lx aircr=0x%08lx dfsr=0x%08lx rcc_csr_before=0x%08lx rcc_csr_after=0x%08lx\n",
               (unsigned long)target.reset_method,
               (unsigned long)target.cpuid,
               (unsigned long)target.dbgmcu_idcode,
               (unsigned long)target.dbgmcu_cr,
               (unsigned long)target.dbgmcu_apb1_fz,
               (unsigned long)target.dhcsr_before,
               (unsigned long)target.dhcsr_debugen,
               (unsigned long)target.dhcsr_after_reset,
               (unsigned long)target.demcr,
               (unsigned long)target.demcr_after_reset,
               (unsigned long)target.aircr,
               (unsigned long)target.dfsr,
               (unsigned long)target.rcc_csr_before_reset,
               (unsigned long)target.rcc_csr_after_reset);
        printf("last_swd ack=0x%02x data=0x%08lx parity=%lu/%lu\n",
               debug.ack,
               (unsigned long)debug.data,
               (unsigned long)debug.parity,
               (unsigned long)debug.expected_parity);
        printf("swd_stats ok=%lu wait=%lu fault=%lu proto=%lu parity=%lu\n",
               (unsigned long)stats.ack_ok,
               (unsigned long)stats.ack_wait,
               (unsigned long)stats.ack_fault,
               (unsigned long)stats.ack_protocol,
               (unsigned long)stats.parity_errors);
        goto done;
    }
    printf("reset-halt ok method=%lu cpuid=0x%08lx dbgmcu_id=0x%08lx dhcsr=0x%08lx demcr=0x%08lx demcr_post=0x%08lx aircr=0x%08lx dfsr=0x%08lx rcc_csr_before=0x%08lx rcc_csr_after=0x%08lx\n",
           (unsigned long)target.reset_method,
           (unsigned long)target.cpuid,
           (unsigned long)target.dbgmcu_idcode,
           (unsigned long)target.dhcsr_halt,
           (unsigned long)target.demcr,
           (unsigned long)target.demcr_after_reset,
           (unsigned long)target.aircr,
           (unsigned long)target.dfsr,
           (unsigned long)target.rcc_csr_before_reset,
           (unsigned long)target.rcc_csr_after_reset);

    if (!swd_memap_init(&memap)) {
        swd_debug_t debug = swd_debug_get();
        printf("MEM-AP init failed dp_id=0x%08lx ap_idr=0x%08lx ctrl=0x%08lx errors=%lu\n",
               (unsigned long)memap.dp_idcode,
               (unsigned long)memap.ap_idr,
               (unsigned long)memap.ctrl_stat,
               (unsigned long)memap.transfer_errors);
        printf("last_swd ack=0x%02x data=0x%08lx parity=%lu/%lu\n",
               debug.ack,
               (unsigned long)debug.data,
               (unsigned long)debug.parity,
               (unsigned long)debug.expected_parity);
        goto done;
    }

    printf("MEM-AP ready dp_id=0x%08lx ap_idr=0x%08lx ctrl=0x%08lx errors=%lu\n",
           (unsigned long)memap.dp_idcode,
           (unsigned long)memap.ap_idr,
           (unsigned long)memap.ctrl_stat,
           (unsigned long)memap.transfer_errors);

    print_target_probe_reads(profile, sram_base);
    print_mem_write_read("SRAM", sram_base, 0x12345678u);

    print_mem_write_read("SRAM-halt", sram_base, 0x89abcdefu);

    if (!profile->init_clock(&target)) {
        printf("clock init failed rcc_cr=0x%08lx rcc_cfgr=0x%08lx flash_acr=0x%08lx\n",
               (unsigned long)target.rcc_cr,
               (unsigned long)target.rcc_cfgr,
               (unsigned long)target.flash_acr);
        if (profile->id == SWD_TARGET_H750) {
            printf("h750 clock detail pllckselr=0x%08lx pllcfgr=0x%08lx pll1divr=0x%08lx d1cfgr=0x%08lx pwr_cr3=0x%08lx pwr_d3cr=0x%08lx syscfg_pwrcr=0x%08lx\n",
                   (unsigned long)target.rcc_pllckselr,
                   (unsigned long)target.rcc_pllcfgr,
                   (unsigned long)target.rcc_pll1divr,
                   (unsigned long)target.rcc_d1cfgr,
                   (unsigned long)target.pwr_cr3,
                   (unsigned long)target.pwr_d3cr,
                   (unsigned long)target.syscfg_pwrcr);
        }
        goto done;
    }
    printf("clock ok %s rcc_cr=0x%08lx rcc_cfgr=0x%08lx flash_acr=0x%08lx\n",
           profile->clock_name,
           (unsigned long)target.rcc_cr,
           (unsigned long)target.rcc_cfgr,
           (unsigned long)target.flash_acr);
    if (profile->id == SWD_TARGET_H750) {
        printf("h750 clock detail pllckselr=0x%08lx pllcfgr=0x%08lx pll1divr=0x%08lx d1cfgr=0x%08lx pwr_cr3=0x%08lx pwr_d3cr=0x%08lx syscfg_pwrcr=0x%08lx\n",
               (unsigned long)target.rcc_pllckselr,
               (unsigned long)target.rcc_pllcfgr,
               (unsigned long)target.rcc_pll1divr,
               (unsigned long)target.rcc_d1cfgr,
               (unsigned long)target.pwr_cr3,
               (unsigned long)target.pwr_d3cr,
               (unsigned long)target.syscfg_pwrcr);
    }
    swd_debug_marker_toggle();

    printf("\nSRAM benchmark base=0x%08lx\n", (unsigned long)sram_base);
    if (request.benchmark_hz) {
        stm32l452_sram_bench_t r = run_sram_benchmark_command(
            request,
            request.benchmark_hz,
            sram_base,
            DEFAULT_SINGLE_WORDS);
        print_bench_result(r);
        usb_hid_boot_task();
    } else {
        for (size_t i = 0; i < sizeof(bench_points) / sizeof(bench_points[0]); i++) {
            stm32l452_sram_bench_t r = run_sram_benchmark_command(
                request,
                bench_points[i].hz,
                sram_base,
                bench_points[i].words);
            print_bench_result(r);
            usb_hid_boot_task();
        }
    }

done:
    printf("\nDone. Send HID command 0x%02x to repeat.\n", request.command);
    fflush(stdout);
}

int main(void)
{
    stdio_init_all();
    sleep_ms(2500);

    while (true) {
        swd_run_request_t request = wait_for_start_command();
        if (request.command == HID_CMD_TURNAROUND_TEST) {
            run_turnaround_selftest(request);
        } else if (request.command == HID_CMD_FAKE_ACK_WRITE_TEST) {
            run_fake_ack_write_selftest(request);
        } else if (request.command == HID_CMD_AP_DIAG_TEST) {
            run_ap_diag_test(request);
        } else {
            run_swd_benchmark(request);
        }
    }
}
