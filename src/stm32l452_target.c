#include "stm32l452_target.h"

#include "hardware/gpio.h"
#include "pico/stdlib.h"
#include "swd_host.h"
#include "swd_memap.h"

#define ARM_CPUID 0xe000ed00u
#define ARM_AIRCR 0xe000ed0cu
#define ARM_DFSR 0xe000ed30u
#define ARM_DEMCR 0xe000edFCu
#define ARM_DHCSR 0xe000edf0u

#define DBGMCU_CR 0xe0042004u
#define DBGMCU_APB1_FZ 0xe0042008u
#define DBGMCU_CR_DBG_SLEEP_STOP_STANDBY 0x00000007u
#define DBGMCU_APB1_FZ_IWDG_WWDG 0x00001800u

#define DHCSR_DBGKEY 0xa05f0000u
#define DHCSR_C_DEBUGEN 0x00000001u
#define DHCSR_C_HALT 0x00000002u
#define DHCSR_C_STEP 0x00000004u
#define DHCSR_C_MASKINTS 0x00000008u
#define DHCSR_S_HALT 0x00020000u

#define DEMCR_VC_CORERESET (1u << 0)
#define DEMCR_VC_BUSERR (1u << 8)
#define DEMCR_VC_HARDERR (1u << 10)
#define DEMCR_TRCENA (1u << 24)

#define AIRCR_VECTKEY 0x05fa0000u
#define AIRCR_SYSRESETREQ (1u << 2)
#define AIRCR_VECTRESET (1u << 0)
#define AIRCR_PRIGROUP_MASK 0x00000700u

#define DFSR_CLEAR_ALL 0x0000001fu

#define FLASH_ACR 0x40022000u
#define RCC_BASE 0x40021000u
#define RCC_CR (RCC_BASE + 0x00u)
#define RCC_CFGR (RCC_BASE + 0x08u)
#define RCC_PLLCFGR (RCC_BASE + 0x0cu)
#define RCC_CSR (RCC_BASE + 0x94u)

#define RCC_CR_HSION (1u << 8)
#define RCC_CR_HSIRDY (1u << 10)
#define RCC_CR_PLLON (1u << 24)
#define RCC_CR_PLLRDY (1u << 25)

#define RCC_CFGR_SW_MASK 0x3u
#define RCC_CFGR_SW_PLL 0x3u
#define RCC_CFGR_SWS_MASK (0x3u << 2)
#define RCC_CFGR_SWS_PLL (0x3u << 2)

#define RCC_PLLCFGR_PLLSRC_HSI 0x2u
#define RCC_PLLCFGR_PLLN_SHIFT 8u
#define RCC_PLLCFGR_PLLREN (1u << 24)

#define RCC_CSR_RMVF (1u << 23)

#define FLASH_ACR_LATENCY_4WS 0x4u
#define FLASH_ACR_PRFTEN (1u << 8)
#define FLASH_ACR_ICEN (1u << 9)
#define FLASH_ACR_DCEN (1u << 10)

static uint32_t pattern_for(uint32_t index)
{
    return 0xa5a50000u ^ (index * 0x9e3779b9u) ^ (index << 16);
}

static void high_speed_marker_pulse(void)
{
    gpio_set_function(SWD_DEBUG_MARKER_PIN, GPIO_FUNC_SIO);
    gpio_disable_pulls(SWD_DEBUG_MARKER_PIN);
    gpio_set_dir(SWD_DEBUG_MARKER_PIN, GPIO_OUT);
    gpio_put(SWD_DEBUG_MARKER_PIN, 0);
    sleep_us(1);
    gpio_put(SWD_DEBUG_MARKER_PIN, 1);
    sleep_us(3);
    gpio_put(SWD_DEBUG_MARKER_PIN, 0);
}

static void fill_swd_bench_debug(stm32l452_sram_bench_t *result)
{
    swd_stats_t stats = swd_stats_get();
    swd_debug_t debug = swd_debug_get();

    result->ack_ok = stats.ack_ok;
    result->ack_wait = stats.ack_wait;
    result->ack_fault = stats.ack_fault;
    result->ack_protocol = stats.ack_protocol;
    result->parity_errors = stats.parity_errors;
    result->last_ack = debug.ack;
    result->last_data = debug.data;
    result->last_parity = debug.parity;
    result->last_expected_parity = debug.expected_parity;
}

static bool poll_bits(uint32_t addr, uint32_t mask, uint32_t expected, uint32_t *last)
{
    uint32_t value = 0;

    for (uint32_t i = 0; i < 2000; i++) {
        if (!swd_mem_read32(addr, &value)) {
            return false;
        }
        if ((value & mask) == expected) {
            if (last) {
                *last = value;
            }
            return true;
        }
    }
    if (last) {
        *last = value;
    }
    return false;
}

static bool enable_debug_and_freeze(stm32l452_init_t *result)
{
    uint32_t dhcsr_before = 0;
    uint32_t dhcsr_debugen = 0;
    uint32_t dhcsr_ctrl = 0;
    uint32_t dbgmcu_cr = 0;
    uint32_t dbgmcu_apb1_fz = 0;
    uint32_t cpuid = 0;
    bool ok = true;

    ok = ok && swd_mem_read32(ARM_CPUID, &cpuid);
    ok = ok && swd_mem_write32(DBGMCU_CR, DBGMCU_CR_DBG_SLEEP_STOP_STANDBY);
    ok = ok && swd_mem_read32(DBGMCU_CR, &dbgmcu_cr);
    ok = ok && swd_mem_write32(DBGMCU_APB1_FZ, DBGMCU_APB1_FZ_IWDG_WWDG);
    ok = ok && swd_mem_read32(DBGMCU_APB1_FZ, &dbgmcu_apb1_fz);
    ok = ok && swd_mem_read32(ARM_DHCSR, &dhcsr_before);

    dhcsr_ctrl = (dhcsr_before | DHCSR_C_DEBUGEN) &
                 ~(DHCSR_C_HALT | DHCSR_C_STEP | DHCSR_C_MASKINTS);
    ok = ok && swd_mem_write32(ARM_DHCSR, DHCSR_DBGKEY | (dhcsr_ctrl & 0x0000ffffu));
    ok = ok && swd_mem_read32(ARM_DHCSR, &dhcsr_debugen);

    if (result) {
        result->cpuid = cpuid;
        result->dhcsr_before = dhcsr_before;
        result->dhcsr_debugen = dhcsr_debugen;
        result->dbgmcu_cr = dbgmcu_cr;
        result->dbgmcu_apb1_fz = dbgmcu_apb1_fz;
    }
    return ok;
}

bool stm32l452_halt_core(stm32l452_init_t *result)
{
    uint32_t dhcsr_debugen = 0;
    uint32_t dhcsr_halt = 0;
    uint32_t dhcsr_ctrl = 0;
    bool ok = enable_debug_and_freeze(result);

    if (result) {
        dhcsr_debugen = result->dhcsr_debugen;
    }
    dhcsr_ctrl = (dhcsr_debugen | DHCSR_C_DEBUGEN | DHCSR_C_HALT) &
                 ~(DHCSR_C_STEP | DHCSR_C_MASKINTS);
    ok = ok && swd_mem_write32(ARM_DHCSR, DHCSR_DBGKEY | (dhcsr_ctrl & 0x0000ffffu));
    ok = ok && poll_bits(ARM_DHCSR, DHCSR_S_HALT, DHCSR_S_HALT, &dhcsr_halt);

    if (result) {
        result->halt_ok = ok;
        result->dhcsr_halt = dhcsr_halt;
    }
    return ok;
}

static bool wait_after_core_reset(uint32_t sleep_ms_after_reset,
                                  uint32_t *dhcsr_out,
                                  uint32_t *demcr_out)
{
    uint32_t dhcsr = 0;

    sleep_ms(sleep_ms_after_reset);
    (void)swd_memap_init(NULL);
    (void)swd_mem_read32(ARM_DEMCR, demcr_out);

    for (uint32_t i = 0; i < 200; i++) {
        if (swd_mem_read32(ARM_DHCSR, &dhcsr)) {
            if ((dhcsr & DHCSR_S_HALT) == DHCSR_S_HALT) {
                if (dhcsr_out) {
                    *dhcsr_out = dhcsr;
                }
                return true;
            }
            uint32_t dhcsr_ctrl = (dhcsr | DHCSR_C_DEBUGEN | DHCSR_C_HALT) &
                                  ~(DHCSR_C_STEP | DHCSR_C_MASKINTS);
            (void)swd_mem_write32(ARM_DHCSR, DHCSR_DBGKEY | (dhcsr_ctrl & 0x0000ffffu));
        } else if ((i & 0x0fu) == 0x0fu) {
            (void)swd_memap_init(NULL);
        }
        sleep_ms(1);
    }

    if (dhcsr_out) {
        *dhcsr_out = dhcsr;
    }
    return false;
}

static bool stm32l452_hardware_reset_halt(stm32l452_init_t *result,
                                          uint32_t demcr_request)
{
    uint32_t cpuid = 0;
    uint32_t dhcsr_before = 0;
    uint32_t dhcsr = 0;
    uint32_t demcr = 0;
    uint32_t demcr_after_reset = 0;
    uint32_t dfsr = 0;
    uint32_t rcc_csr_before = 0;
    uint32_t rcc_csr_after = 0;
    uint32_t dbgmcu_cr = 0;
    uint32_t dbgmcu_apb1_fz = 0;
    bool ok;
    bool halted = false;

    swd_target_reset_assert(true);
    sleep_ms(10);

    ok = swd_memap_init(NULL);
    if (ok) {
        (void)swd_mem_read32(ARM_CPUID, &cpuid);
        (void)swd_mem_read32(ARM_DHCSR, &dhcsr_before);
        (void)swd_mem_read32(RCC_CSR, &rcc_csr_before);
        ok = ok && swd_mem_write32(ARM_DFSR, DFSR_CLEAR_ALL);
        ok = ok && swd_mem_write32(ARM_DHCSR, DHCSR_DBGKEY | DHCSR_C_DEBUGEN | DHCSR_C_HALT);
        ok = ok && swd_mem_write32(ARM_DEMCR, demcr_request);
        ok = ok && swd_mem_read32(ARM_DEMCR, &demcr);
    }

    swd_target_reset_assert(false);
    sleep_us(100);
    (void)swd_memap_init(NULL);

    for (uint32_t i = 0; i < 200; i++) {
        if (swd_mem_read32(ARM_DHCSR, &dhcsr)) {
            if ((dhcsr & DHCSR_S_HALT) == DHCSR_S_HALT) {
                halted = true;
                break;
            }
            (void)swd_mem_write32(ARM_DHCSR, DHCSR_DBGKEY | DHCSR_C_DEBUGEN | DHCSR_C_HALT);
        } else if ((i & 0x0fu) == 0x0fu) {
            (void)swd_memap_init(NULL);
        }
        sleep_ms(1);
    }

    (void)swd_mem_read32(ARM_DEMCR, &demcr_after_reset);
    (void)swd_mem_read32(ARM_DFSR, &dfsr);
    (void)swd_mem_read32(RCC_CSR, &rcc_csr_after);

    if (halted) {
        (void)swd_mem_write32(DBGMCU_CR, DBGMCU_CR_DBG_SLEEP_STOP_STANDBY);
        (void)swd_mem_read32(DBGMCU_CR, &dbgmcu_cr);
        (void)swd_mem_write32(DBGMCU_APB1_FZ, DBGMCU_APB1_FZ_IWDG_WWDG);
        (void)swd_mem_read32(DBGMCU_APB1_FZ, &dbgmcu_apb1_fz);
    }

    if (result) {
        result->halt_ok = halted;
        result->cpuid = cpuid;
        result->dhcsr_before = dhcsr_before;
        result->dhcsr_debugen = dhcsr_before;
        result->dhcsr_after_reset = dhcsr;
        result->dhcsr_halt = dhcsr;
        result->demcr = demcr;
        result->demcr_after_reset = demcr_after_reset;
        result->aircr = 0;
        result->dfsr = dfsr;
        result->rcc_csr_before_reset = rcc_csr_before;
        result->rcc_csr_after_reset = rcc_csr_after;
        result->reset_method = 3;
        result->dbgmcu_cr = dbgmcu_cr;
        result->dbgmcu_apb1_fz = dbgmcu_apb1_fz;
    }

    return halted;
}

bool stm32l452_reset_halt_core(stm32l452_init_t *result)
{
    const uint32_t demcr_request = DEMCR_TRCENA |
                                   DEMCR_VC_HARDERR |
                                   DEMCR_VC_BUSERR |
                                   DEMCR_VC_CORERESET;
    return stm32l452_hardware_reset_halt(result, demcr_request);
}

bool stm32l452_init_hsi_pll_80mhz(stm32l452_init_t *result)
{
    uint32_t cr = 0;
    uint32_t cfgr = 0;
    uint32_t acr = 0;
    uint32_t pllcfgr;
    bool ok = true;

    ok = ok && swd_mem_write32(FLASH_ACR,
                               FLASH_ACR_LATENCY_4WS |
                               FLASH_ACR_PRFTEN |
                               FLASH_ACR_ICEN |
                               FLASH_ACR_DCEN);
    ok = ok && poll_bits(FLASH_ACR, 0x7u, FLASH_ACR_LATENCY_4WS, &acr);

    ok = ok && swd_mem_read32(RCC_CR, &cr);
    ok = ok && swd_mem_write32(RCC_CR, cr | RCC_CR_HSION);
    ok = ok && poll_bits(RCC_CR, RCC_CR_HSIRDY, RCC_CR_HSIRDY, &cr);

    if (cr & RCC_CR_PLLON) {
        ok = ok && swd_mem_write32(RCC_CR, cr & ~RCC_CR_PLLON);
        ok = ok && poll_bits(RCC_CR, RCC_CR_PLLRDY, 0, &cr);
    }

    pllcfgr = RCC_PLLCFGR_PLLSRC_HSI |
              (10u << RCC_PLLCFGR_PLLN_SHIFT) |
              RCC_PLLCFGR_PLLREN;
    ok = ok && swd_mem_write32(RCC_PLLCFGR, pllcfgr);
    ok = ok && swd_mem_read32(RCC_CR, &cr);
    ok = ok && swd_mem_write32(RCC_CR, cr | RCC_CR_PLLON);
    ok = ok && poll_bits(RCC_CR, RCC_CR_PLLRDY, RCC_CR_PLLRDY, &cr);

    ok = ok && swd_mem_read32(RCC_CFGR, &cfgr);
    cfgr = (cfgr & ~RCC_CFGR_SW_MASK) | RCC_CFGR_SW_PLL;
    ok = ok && swd_mem_write32(RCC_CFGR, cfgr);
    ok = ok && poll_bits(RCC_CFGR, RCC_CFGR_SWS_MASK, RCC_CFGR_SWS_PLL, &cfgr);
    ok = ok && swd_mem_read32(FLASH_ACR, &acr);

    if (result) {
        result->clock_ok = ok;
        result->rcc_cr = cr;
        result->rcc_cfgr = cfgr;
        result->flash_acr = acr;
    }
    return ok;
}

static void init_benchmark_buffers(uint32_t *tx, uint32_t *rx, uint32_t words)
{
    for (uint32_t i = 0; i < words; i++) {
        tx[i] = pattern_for(i);
        rx[i] = 0;
    }
}

static uint32_t clamp_benchmark_words(uint32_t words)
{
    enum { MAX_WORDS = 256 };

    return words > MAX_WORDS ? MAX_WORDS : words;
}

stm32l452_sram_bench_t stm32l452_sram_benchmark(uint32_t swclk_hz, uint32_t base_addr, uint32_t words)
{
    enum { MAX_WORDS = 256 };
    static uint32_t tx[MAX_WORDS];
    static uint32_t rx[MAX_WORDS];
    words = clamp_benchmark_words(words);
    stm32l452_sram_bench_t result = {
        .swclk_hz = swclk_hz,
        .mode = STM32L452_SRAM_BENCH_RW,
        .words = words,
    };
    absolute_time_t t0;
    absolute_time_t t1;

    init_benchmark_buffers(tx, rx, words);

    high_speed_marker_pulse();
    swd_host_set_clock(swclk_hz);
    sleep_ms(2);
    swd_stats_reset();

    t0 = get_absolute_time();
    result.ok = swd_mem_write_block32(base_addr, tx, words);
    t1 = get_absolute_time();
    result.write_us = (uint32_t)absolute_time_diff_us(t0, t1);
    swd_debug_marker_toggle();
    if (!result.ok) {
        result.transfer_errors++;
        fill_swd_bench_debug(&result);
        return result;
    }

    t0 = get_absolute_time();
    result.ok = swd_mem_read_block32(base_addr, rx, words);
    t1 = get_absolute_time();
    result.read_us = (uint32_t)absolute_time_diff_us(t0, t1);
    swd_debug_marker_toggle();
    if (!result.ok) {
        result.transfer_errors++;
        fill_swd_bench_debug(&result);
        return result;
    }

    for (uint32_t i = 0; i < words; i++) {
        if (rx[i] != tx[i]) {
            if (result.verify_errors == 0u) {
                result.first_bad_index = i;
                result.first_bad_expected = tx[i];
                result.first_bad_actual = rx[i];
            }
            result.verify_errors++;
        }
    }
    result.ok = result.verify_errors == 0;
    fill_swd_bench_debug(&result);
    return result;
}

stm32l452_sram_bench_t stm32l452_sram_write_benchmark(uint32_t swclk_hz,
                                                      uint32_t flush_hz,
                                                      uint32_t base_addr,
                                                      uint32_t words)
{
    enum { MAX_WORDS = 256 };
    static uint32_t tx[MAX_WORDS];
    static uint32_t rx[MAX_WORDS];
    words = clamp_benchmark_words(words);
    stm32l452_sram_bench_t result = {
        .swclk_hz = swclk_hz,
        .mode = STM32L452_SRAM_BENCH_WRITE_ONLY,
        .words = words,
    };
    absolute_time_t t0;
    absolute_time_t t1;

    init_benchmark_buffers(tx, rx, words);

    if (flush_hz) {
        swd_host_set_clock(flush_hz);
        sleep_us(10);
    }
    result.ok = swd_mem_write_block32_setup(base_addr);
    if (!result.ok) {
        result.transfer_errors++;
        fill_swd_bench_debug(&result);
        return result;
    }

    high_speed_marker_pulse();
    swd_host_set_clock(swclk_hz);
    sleep_ms(2);
    swd_stats_reset();

    t0 = get_absolute_time();
    result.ok = swd_mem_write_block32_data_no_flush(base_addr, tx, words);
    t1 = get_absolute_time();
    result.write_us = (uint32_t)absolute_time_diff_us(t0, t1);
    swd_debug_marker_toggle();
    if (!result.ok) {
        result.transfer_errors++;
        fill_swd_bench_debug(&result);
        return result;
    }

    if (flush_hz) {
        swd_host_set_clock(flush_hz);
        sleep_us(10);
    }
    result.ok = swd_mem_flush_ap_write();
    if (!result.ok) {
        result.transfer_errors++;
    }

    fill_swd_bench_debug(&result);
    return result;
}

stm32l452_sram_bench_t stm32l452_sram_read_benchmark(uint32_t swclk_hz,
                                                     uint32_t preload_hz,
                                                     uint32_t base_addr,
                                                     uint32_t words)
{
    enum { MAX_WORDS = 256 };
    static uint32_t tx[MAX_WORDS];
    static uint32_t rx[MAX_WORDS];
    words = clamp_benchmark_words(words);
    stm32l452_sram_bench_t result = {
        .swclk_hz = swclk_hz,
        .mode = STM32L452_SRAM_BENCH_READ_ONLY,
        .words = words,
    };
    absolute_time_t t0;
    absolute_time_t t1;

    init_benchmark_buffers(tx, rx, words);

    if (preload_hz) {
        swd_host_set_clock(preload_hz);
        sleep_ms(2);
    }

    t0 = get_absolute_time();
    result.ok = swd_mem_write_block32(base_addr, tx, words);
    t1 = get_absolute_time();
    result.write_us = (uint32_t)absolute_time_diff_us(t0, t1);
    if (!result.ok) {
        result.transfer_errors++;
        fill_swd_bench_debug(&result);
        return result;
    }

    if (preload_hz) {
        swd_host_set_clock(preload_hz);
        sleep_us(10);
    }
    result.ok = swd_mem_read_block32_setup(base_addr);
    if (!result.ok) {
        result.transfer_errors++;
        fill_swd_bench_debug(&result);
        return result;
    }

    high_speed_marker_pulse();
    swd_host_set_clock(swclk_hz);
    sleep_ms(2);
    swd_stats_reset();

    t0 = get_absolute_time();
    result.ok = swd_mem_read_block32_data(base_addr, rx, words);
    t1 = get_absolute_time();
    result.read_us = (uint32_t)absolute_time_diff_us(t0, t1);
    swd_debug_marker_toggle();
    if (!result.ok) {
        result.transfer_errors++;
        fill_swd_bench_debug(&result);
        return result;
    }

    for (uint32_t i = 0; i < words; i++) {
        if (rx[i] != tx[i]) {
            if (result.verify_errors == 0u) {
                result.first_bad_index = i;
                result.first_bad_expected = tx[i];
                result.first_bad_actual = rx[i];
            }
            result.verify_errors++;
        }
    }
    result.ok = result.verify_errors == 0;
    fill_swd_bench_debug(&result);
    return result;
}
