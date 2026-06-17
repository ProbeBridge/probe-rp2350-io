#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SWDIO_PIN 21u
#define SWCLK_PIN 22u
#define SWDIO_TEST_PIN 20u
#define SWD_DEBUG_MARKER_PIN 16u
#define NRST_PULL_PIN 26u
#define NRST_PIN 27u
#define SWD_DAP_PACKET_SIZE 512u
#define SWD_DAP_TRANSFER_BLOCK_READ_WORD_MAX ((SWD_DAP_PACKET_SIZE - 4u) / 4u)
#define SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX ((SWD_DAP_PACKET_SIZE - 5u) / 4u)

enum {
    SWD_ACK_OK = 1,
    SWD_ACK_WAIT = 2,
    SWD_ACK_FAULT = 4,
};

typedef struct {
    uint32_t ack_ok;
    uint32_t ack_wait;
    uint32_t ack_fault;
    uint32_t ack_protocol;
    uint32_t parity_errors;
} swd_stats_t;

typedef struct {
    uint8_t ack;
    uint32_t data;
    uint32_t parity;
    uint32_t expected_parity;
} swd_debug_t;

typedef struct {
    uint32_t transferred;
    uint8_t ack;
} swd_burst_result_t;

typedef struct {
    uint32_t requested_hz;
    uint32_t sys_hz;
    uint32_t tx_cycles;
    uint32_t rx_cycles;
    uint32_t reqack_cycles;
    uint32_t wdata_cycles;
    uint32_t rtxn_cycles;
    uint32_t tx_div256;
    uint32_t rx_div256;
    uint32_t reqack_div256;
    uint32_t wdata_div256;
    uint32_t rtxn_div256;
    uint32_t tx_hz;
    uint32_t rx_hz;
    uint32_t reqack_hz;
    uint32_t wdata_hz;
    uint32_t rtxn_hz;
} swd_clock_info_t;

void swd_host_init(uint32_t swclk_hz);
void swd_host_set_clock(uint32_t swclk_hz);
void swd_host_calc_clock_info(uint32_t swclk_hz, swd_clock_info_t *info);
void swd_host_get_clock_info(swd_clock_info_t *info);
const char *swd_host_backend_name(void);
void swd_debug_marker_reset(void);
void swd_debug_marker_toggle(void);
void swd_target_reset_init(void);
void swd_target_reset_assert(bool asserted);
void swd_target_reset_release_hiz(void);
uint8_t swd_turnaround_selftest(uint32_t swclk_hz, uint32_t repeat_count);
uint8_t swd_fake_ack_write_selftest(uint32_t swclk_hz,
                                    uint32_t repeat_count,
                                    uint32_t data,
                                    uint32_t *parity,
                                    uint32_t *fake_status);
void swd_line_reset(void);
void swd_jtag_to_swd(void);
uint8_t swd_read_dp(uint8_t addr, uint32_t *data);
uint8_t swd_write_dp(uint8_t addr, uint32_t data);
uint8_t swd_read_ap_reg(uint8_t addr, uint32_t *data);
uint8_t swd_write_ap_reg(uint8_t addr, uint32_t data);
swd_burst_result_t swd_read_dp_reg_burst(uint8_t addr, uint32_t *data, uint32_t count);
swd_burst_result_t swd_read_ap_reg_burst(uint8_t addr, uint32_t *data, uint32_t count);
swd_burst_result_t swd_write_ap_reg_burst(uint8_t addr, const uint32_t *data, uint32_t count);
uint8_t swd_read_idcode(uint32_t *idcode);
void swd_stats_reset(void);
swd_stats_t swd_stats_get(void);
swd_debug_t swd_debug_get(void);
