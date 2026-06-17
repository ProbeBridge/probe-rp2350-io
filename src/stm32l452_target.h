#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool halt_ok;
    bool clock_ok;
    uint32_t cpuid;
    uint32_t dhcsr_before;
    uint32_t dhcsr_debugen;
    uint32_t dhcsr_halt;
    uint32_t dhcsr_after_reset;
    uint32_t demcr;
    uint32_t demcr_after_reset;
    uint32_t aircr;
    uint32_t dfsr;
    uint32_t rcc_csr_before_reset;
    uint32_t rcc_csr_after_reset;
    uint32_t reset_method;
    uint32_t dbgmcu_idcode;
    uint32_t dbgmcu_cr;
    uint32_t dbgmcu_apb1_fz;
    uint32_t rcc_cr;
    uint32_t rcc_cfgr;
    uint32_t rcc_pllcfgr;
    uint32_t rcc_pllckselr;
    uint32_t rcc_pll1divr;
    uint32_t rcc_d1cfgr;
    uint32_t pwr_cr3;
    uint32_t pwr_d3cr;
    uint32_t syscfg_pwrcr;
    uint32_t flash_acr;
} stm32l452_init_t;

typedef enum {
    STM32L452_SRAM_BENCH_RW = 0,
    STM32L452_SRAM_BENCH_WRITE_ONLY = 1,
    STM32L452_SRAM_BENCH_READ_ONLY = 2,
} stm32l452_sram_bench_mode_t;

typedef struct {
    uint32_t swclk_hz;
    uint32_t mode;
    uint32_t words;
    uint32_t write_us;
    uint32_t read_us;
    uint32_t verify_errors;
    uint32_t first_bad_index;
    uint32_t first_bad_expected;
    uint32_t first_bad_actual;
    uint32_t transfer_errors;
    uint32_t ack_ok;
    uint32_t ack_wait;
    uint32_t ack_fault;
    uint32_t ack_protocol;
    uint32_t parity_errors;
    uint8_t last_ack;
    uint32_t last_data;
    uint32_t last_parity;
    uint32_t last_expected_parity;
    bool ok;
} stm32l452_sram_bench_t;

bool stm32l452_halt_core(stm32l452_init_t *result);
bool stm32l452_reset_halt_core(stm32l452_init_t *result);
bool stm32l452_init_hsi_pll_80mhz(stm32l452_init_t *result);
stm32l452_sram_bench_t stm32l452_sram_benchmark(uint32_t swclk_hz, uint32_t base_addr, uint32_t words);
stm32l452_sram_bench_t stm32l452_sram_write_benchmark(uint32_t swclk_hz,
                                                      uint32_t flush_hz,
                                                      uint32_t base_addr,
                                                      uint32_t words);
stm32l452_sram_bench_t stm32l452_sram_read_benchmark(uint32_t swclk_hz,
                                                     uint32_t preload_hz,
                                                     uint32_t base_addr,
                                                     uint32_t words);
