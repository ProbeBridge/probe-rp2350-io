#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t dp_idcode;
    uint32_t ap_idr;
    uint32_t ctrl_stat;
    uint32_t transfer_errors;
} swd_memap_state_t;

typedef struct {
    uint8_t last_ap_addr;
    uint8_t last_ap_ack;
    uint8_t last_flush_ack;
    uint32_t last_ap_value;
    uint32_t last_flush_value;
    uint32_t read_index;
    uint32_t read_chunk;
    uint32_t read_transferred;
    uint32_t read_wait_count;
    uint32_t read_phase;
} swd_memap_debug_t;

typedef struct {
    const char *name;
    uint8_t ok;
    uint8_t ack;
    uint8_t ap_ack;
    uint32_t value;
    uint32_t swd_data;
    uint32_t swd_parity;
    uint32_t swd_expected_parity;
} swd_memap_diag_step_t;

typedef struct {
    uint32_t swclk_hz;
    uint32_t tar_addr;
    uint32_t step_count;
    swd_memap_diag_step_t steps[10];
} swd_memap_diag_t;

bool swd_memap_init(swd_memap_state_t *state);
bool swd_memap_recover(void);
void swd_memap_diag_ap_sequence(uint32_t swclk_hz, uint32_t tar_addr, swd_memap_diag_t *diag);
bool swd_mem_read32(uint32_t addr, uint32_t *value);
bool swd_mem_write32(uint32_t addr, uint32_t value);
bool swd_mem_write32_no_flush(uint32_t addr, uint32_t value);
bool swd_mem_flush_ap_write(void);
bool swd_mem_write_block32(uint32_t addr, const uint32_t *values, uint32_t word_count);
bool swd_mem_write_block32_no_flush(uint32_t addr, const uint32_t *values, uint32_t word_count);
bool swd_mem_write_block32_setup(uint32_t addr);
bool swd_mem_write_block32_data_no_flush(uint32_t addr, const uint32_t *values, uint32_t word_count);
bool swd_mem_read_block32(uint32_t addr, uint32_t *values, uint32_t word_count);
bool swd_mem_read_block32_setup(uint32_t addr);
bool swd_mem_read_block32_data(uint32_t addr, uint32_t *values, uint32_t word_count);
swd_memap_debug_t swd_memap_debug_get(void);
