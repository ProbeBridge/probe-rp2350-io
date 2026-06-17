#include "swd_memap.h"

#include "pico/stdlib.h"
#include "swd_host.h"

#define DP_ABORT_REG 0x00u
#define DP_CTRL_STAT 0x04u
#define DP_SELECT 0x08u
#define DP_RDBUFF 0x0cu

#define AP_CSW 0x00u
#define AP_TAR 0x04u
#define AP_DRW 0x0cu
#define AP_BD0 0x10u
#define AP_IDR 0xfcu

#define DP_ABORT_CLEAR 0x0000001fu
#define DP_ABORT_CLEAR_STICKY 0x0000001eu
#define DP_POWER_REQ 0x50000000u
#define DP_POWER_REQ_CLEAR_STICKY 0x50000022u
#define DP_POWER_REQ_DEBUG_RESET 0x54000000u
#define DP_POWER_DEBUG_ACK 0x20000000u

#define MEM_AP_CSW_32BIT_INC 0x23000052u
#define MEM_AP_CSW_32BIT_NOINC 0x23000042u
#define SWD_RETRY_COUNT 128u
#define SWD_WRITE_AP_BURST_MAX SWD_DAP_TRANSFER_BLOCK_WRITE_WORD_MAX
#define SWD_READ_AP_BURST_MAX SWD_DAP_TRANSFER_BLOCK_READ_WORD_MAX
#define SWD_READ_AP_FAST_CHUNK_MAX SWD_READ_AP_BURST_MAX
#define SWD_READ_AP_RDBUFF_SETTLE_US 0u
#define SWD_POWERUP_ATTEMPTS 2u
#define SWD_POWERUP_POLL_COUNT 64u
#define SWD_MEMAP_INIT_ATTEMPTS 3u
#define SWD_AP_IDR_STM32L452 0x24770011u
#define SWD_AP_IDR_STM32H750 0x84770001u
#define SWD_DIAG_HBPROBE_DP 0xfffffffcu
#define SWD_DIAG_HBPROBE_DP_NRST_HIZ 0xfffffffbu

static uint32_t s_select_cache = 0xffffffffu;
static uint32_t s_errors;
static swd_memap_debug_t s_debug;

static swd_memap_diag_step_t *diag_next_step(swd_memap_diag_t *diag, const char *name)
{
    swd_memap_diag_step_t *step;

    if (!diag || diag->step_count >= (sizeof(diag->steps) / sizeof(diag->steps[0]))) {
        return NULL;
    }
    step = &diag->steps[diag->step_count++];
    *step = (swd_memap_diag_step_t){0};
    step->name = name;
    return step;
}

static void diag_capture_swd(swd_memap_diag_step_t *step, uint8_t ack, uint32_t value, bool ok)
{
    swd_debug_t swd = swd_debug_get();

    if (!step) {
        return;
    }
    step->ok = ok ? 1u : 0u;
    step->ack = ack;
    step->ap_ack = s_debug.last_ap_ack;
    step->value = value;
    step->swd_data = swd.data;
    step->swd_parity = swd.parity;
    step->swd_expected_parity = swd.expected_parity;
}

static bool swd_known_mem_ap_idr(uint32_t value)
{
    return value == SWD_AP_IDR_STM32L452 || value == SWD_AP_IDR_STM32H750;
}

static uint8_t retry_write_dp(uint8_t addr, uint32_t value)
{
    uint8_t ack = 0;

    for (uint32_t i = 0; i < SWD_RETRY_COUNT; i++) {
        ack = swd_write_dp(addr, value);
        if (ack != SWD_ACK_WAIT) {
            break;
        }
        sleep_us(5);
    }
    return ack;
}

static uint8_t retry_read_dp(uint8_t addr, uint32_t *value)
{
    uint8_t ack = 0;

    for (uint32_t i = 0; i < SWD_RETRY_COUNT; i++) {
        ack = swd_read_dp(addr, value);
        if (ack != SWD_ACK_WAIT) {
            break;
        }
        sleep_us(5);
    }
    return ack;
}

static uint8_t read_dp_pio_burst_once(uint8_t addr, uint32_t *value)
{
    uint32_t data = 0;
    swd_burst_result_t burst = swd_read_dp_reg_burst(addr, &data, 1u);

    if (burst.ack == SWD_ACK_OK && burst.transferred == 1u) {
        if (value) {
            *value = data;
        }
        return SWD_ACK_OK;
    }
    return burst.ack;
}

static uint8_t retry_write_ap(uint8_t addr, uint32_t value)
{
    uint8_t ack = 0;

    for (uint32_t i = 0; i < SWD_RETRY_COUNT; i++) {
        ack = swd_write_ap_reg(addr, value);
        if (ack != SWD_ACK_WAIT) {
            break;
        }
        sleep_us(5);
    }
    return ack;
}

static uint8_t retry_read_ap(uint8_t addr, uint32_t *value)
{
    uint8_t ack = 0;

    for (uint32_t i = 0; i < SWD_RETRY_COUNT; i++) {
        ack = swd_read_ap_reg(addr, value);
        if (ack != SWD_ACK_WAIT) {
            break;
        }
        sleep_us(5);
    }
    return ack;
}

static bool swd_write_dp_checked(uint8_t addr, uint32_t value)
{
    if (retry_write_dp(addr, value) != SWD_ACK_OK) {
        s_errors++;
        return false;
    }
    return true;
}

static bool swd_read_dp_checked(uint8_t addr, uint32_t *value)
{
    if (retry_read_dp(addr, value) != SWD_ACK_OK) {
        s_errors++;
        return false;
    }
    return true;
}

static bool swd_power_up_debug(uint32_t *ctrl_out)
{
    uint32_t ctrl = 0;
    uint32_t discard = 0;

    for (uint32_t attempt = 0; attempt < SWD_POWERUP_ATTEMPTS; attempt++) {
        if (!swd_write_dp_checked(DP_ABORT_REG, DP_ABORT_CLEAR_STICKY)) {
            return false;
        }
        if (!swd_read_dp_checked(DP_RDBUFF, &discard)) {
            return false;
        }
        if (!swd_write_dp_checked(DP_SELECT, 0u)) {
            return false;
        }
        s_select_cache = 0u;
        if (!swd_write_dp_checked(DP_CTRL_STAT, DP_POWER_REQ_CLEAR_STICKY)) {
            return false;
        }
        (void)retry_read_dp(DP_CTRL_STAT, &ctrl);
        if (!swd_write_dp_checked(DP_CTRL_STAT, DP_POWER_REQ)) {
            return false;
        }
        for (uint32_t i = 0; i < SWD_POWERUP_POLL_COUNT; i++) {
            if (!swd_read_dp_checked(DP_CTRL_STAT, &ctrl)) {
                return false;
            }
            if ((ctrl & DP_POWER_DEBUG_ACK) == DP_POWER_DEBUG_ACK) {
                if (ctrl_out) {
                    *ctrl_out = ctrl;
                }
                return true;
            }
            sleep_us(5);
        }
    }
    if (ctrl_out) {
        *ctrl_out = ctrl;
    }
    return false;
}

static bool swd_recover_debug_port(void)
{
    uint32_t ctrl;

    swd_jtag_to_swd();
    s_select_cache = 0xffffffffu;
    if (!swd_write_dp_checked(DP_ABORT_REG, DP_ABORT_CLEAR)) {
        return false;
    }
    if (!swd_power_up_debug(&ctrl)) {
        return false;
    }
    return swd_write_dp_checked(DP_SELECT, 0u);
}

static bool swd_select_ap(uint8_t apsel, uint8_t ap_addr)
{
    uint32_t select = ((uint32_t)apsel << 24) | (ap_addr & 0xf0u);

    if (select == s_select_cache) {
        return true;
    }
    if (!swd_write_dp_checked(DP_SELECT, select)) {
        s_select_cache = 0xffffffffu;
        return false;
    }
    s_select_cache = select;
    return true;
}

static bool swd_write_ap(uint8_t ap_addr, uint32_t value)
{
    uint8_t ack;

    if (!swd_select_ap(0, ap_addr)) {
        return false;
    }
    ack = retry_write_ap((uint8_t)(ap_addr & 0x0cu), value);
    s_debug.last_ap_addr = ap_addr;
    s_debug.last_ap_value = value;
    s_debug.last_ap_ack = ack;
    if (ack != SWD_ACK_OK) {
        s_errors++;
        return false;
    }
    return true;
}

static bool swd_write_ap_block(uint8_t ap_addr, uint32_t mem_addr, const uint32_t *values, uint32_t word_count)
{
    uint32_t index = 0;
    uint32_t wait_count = 0;

    if (word_count == 0u) {
        return true;
    }
    if (!swd_select_ap(0, ap_addr)) {
        return false;
    }

    while (index < word_count) {
        uint32_t chunk = word_count - index;

        if (chunk > SWD_WRITE_AP_BURST_MAX) {
            chunk = SWD_WRITE_AP_BURST_MAX;
        }
        swd_burst_result_t burst = swd_write_ap_reg_burst((uint8_t)(ap_addr & 0x0cu),
            &values[index], chunk);

        index += burst.transferred;
        s_debug.last_ap_addr = ap_addr;
        if (burst.transferred) {
            s_debug.last_ap_value = values[index - 1u];
        } else {
            s_debug.last_ap_value = values[index];
        }
        s_debug.last_ap_ack = burst.ack;

        if (burst.ack == SWD_ACK_OK) {
            continue;
        }
        if (burst.ack != SWD_ACK_WAIT || wait_count++ >= SWD_RETRY_COUNT) {
            s_errors++;
            return false;
        }

        sleep_us(5);
        if (!swd_write_ap(AP_TAR, mem_addr + index * 4u)) {
            return false;
        }
        if (!swd_select_ap(0, ap_addr)) {
            return false;
        }
    }

    return true;
}

static bool swd_flush_ap_write(void)
{
    uint32_t discard;
    uint8_t ack;

    ack = retry_read_dp(DP_RDBUFF, &discard);
    s_debug.last_flush_ack = ack;
    s_debug.last_flush_value = discard;
    if (ack != SWD_ACK_OK) {
        s_errors++;
        return false;
    }
    return true;
}

bool swd_mem_flush_ap_write(void)
{
    return swd_flush_ap_write();
}

static bool swd_read_ap(uint8_t ap_addr, uint32_t *value)
{
    uint32_t discard;

    if (!swd_select_ap(0, ap_addr)) {
        return false;
    }
    if (retry_read_ap((uint8_t)(ap_addr & 0x0cu), &discard) != SWD_ACK_OK) {
        s_errors++;
        return false;
    }
    return swd_read_dp_checked(DP_RDBUFF, value);
}

static bool swd_read_ap_block(uint8_t ap_addr, uint32_t mem_addr, uint32_t *values, uint32_t word_count)
{
    uint32_t index = 0;
    uint32_t wait_count = 0;

    if (word_count == 0u) {
        return true;
    }
    if (!values) {
        s_errors++;
        return false;
    }
    if (!swd_select_ap(0, ap_addr)) {
        return false;
    }

    while (index < word_count) {
        uint32_t chunk = word_count - index;

        if (chunk > SWD_READ_AP_BURST_MAX) {
            chunk = SWD_READ_AP_BURST_MAX;
        }
        if (chunk > SWD_READ_AP_FAST_CHUNK_MAX) {
            chunk = SWD_READ_AP_FAST_CHUNK_MAX;
        }
        s_debug.read_phase = 1u;
        s_debug.read_index = index;
        s_debug.read_chunk = chunk;
        s_debug.read_transferred = 0u;
        swd_burst_result_t burst = swd_read_ap_reg_burst((uint8_t)(ap_addr & 0x0cu),
            &values[index], chunk);

        s_debug.last_ap_addr = ap_addr;
        s_debug.last_ap_ack = burst.ack;
        s_debug.read_phase = 2u;
        s_debug.read_transferred = burst.transferred;

        if (burst.transferred > 0u) {
            for (uint32_t i = 1; i < burst.transferred; i++) {
                values[index + i - 1u] = values[index + i];
            }
            if (SWD_READ_AP_RDBUFF_SETTLE_US) {
                sleep_us(SWD_READ_AP_RDBUFF_SETTLE_US);
            }
            uint8_t rdbuff_ack = read_dp_pio_burst_once(DP_RDBUFF,
                &values[index + burst.transferred - 1u]);
            s_debug.last_flush_ack = rdbuff_ack;
            s_debug.last_flush_value = values[index + burst.transferred - 1u];
            if (rdbuff_ack != SWD_ACK_OK) {
                s_debug.read_phase = 7u;
                if (!swd_recover_debug_port()) {
                    return false;
                }
                if (!swd_write_ap(AP_CSW, MEM_AP_CSW_32BIT_INC)) {
                    return false;
                }
                if (!swd_write_ap(AP_TAR, mem_addr + index * 4u)) {
                    s_debug.read_phase = 4u;
                    return false;
                }
                if (!swd_read_ap(ap_addr, &values[index])) {
                    s_debug.read_phase = 8u;
                    return false;
                }
                index++;
                s_debug.read_index = index;
                wait_count++;
                continue;
            }
            s_debug.last_ap_value = values[index + burst.transferred - 1u];
            index += burst.transferred;
            s_debug.read_index = index;
        }

        if (burst.ack == SWD_ACK_OK) {
            continue;
        }
        if (burst.ack != SWD_ACK_WAIT || wait_count++ >= SWD_RETRY_COUNT) {
            s_debug.read_phase = 6u;
            s_debug.read_wait_count = wait_count;
            s_errors++;
            return false;
        }
        s_debug.read_wait_count = wait_count;

        sleep_us(5);
        if (!swd_recover_debug_port()) {
            return false;
        }
        if (!swd_write_ap(AP_CSW, MEM_AP_CSW_32BIT_INC)) {
            return false;
        }
        if (!swd_write_ap(AP_TAR, mem_addr + index * 4u)) {
            s_debug.read_phase = 4u;
            return false;
        }
        if (!swd_select_ap(0, ap_addr)) {
            s_debug.read_phase = 5u;
            return false;
        }
        if (burst.transferred == 0u) {
            if (!swd_read_ap(ap_addr, &values[index])) {
                s_debug.read_phase = 8u;
                return false;
            }
            index++;
            s_debug.read_index = index;
            continue;
        }
    }

    return true;
}

static bool swd_memap_init_once(swd_memap_state_t *state)
{
    uint32_t ctrl = 0;
    uint32_t idcode = 0;
    uint32_t apidr = 0;

    s_select_cache = 0xffffffffu;
    s_errors = 0;
    s_debug = (swd_memap_debug_t){0};

    swd_jtag_to_swd();
    if (!swd_read_dp_checked(DP_ABORT_REG, &idcode)) {
        return false;
    }
    if (state) {
        state->dp_idcode = idcode;
        state->transfer_errors = s_errors;
    }

    if (!swd_write_dp_checked(DP_ABORT_REG, DP_ABORT_CLEAR)) {
        return false;
    }
    if (!swd_power_up_debug(&ctrl)) {
        if (state) {
            state->ctrl_stat = ctrl;
            state->transfer_errors = s_errors;
        }
        return false;
    }
    if (state) {
        state->ctrl_stat = ctrl;
        state->transfer_errors = s_errors;
    }

    if (!swd_write_dp_checked(DP_SELECT, 0u)) {
        return false;
    }
    if (state) {
        state->dp_idcode = idcode;
        state->ctrl_stat = ctrl;
        state->transfer_errors = s_errors;
    }

    if (!swd_read_ap(AP_IDR, &apidr)) {
        return false;
    }
    if (apidr == 0u || apidr == 0xffffffffu) {
        s_errors++;
        if (state) {
            state->ap_idr = apidr;
            state->transfer_errors = s_errors;
        }
        return false;
    }
    if (!swd_write_ap(AP_CSW, MEM_AP_CSW_32BIT_INC)) {
        return false;
    }

    if (state) {
        state->dp_idcode = idcode;
        state->ap_idr = apidr;
        state->transfer_errors = s_errors;
    }
    return true;
}

bool swd_memap_init(swd_memap_state_t *state)
{
    swd_memap_state_t last_state = {0};

    for (uint32_t attempt = 0; attempt < SWD_MEMAP_INIT_ATTEMPTS; attempt++) {
        swd_memap_state_t attempt_state = {0};
        if (swd_memap_init_once(&attempt_state)) {
            if (state) {
                *state = attempt_state;
            }
            return true;
        }
        last_state = attempt_state;
        swd_jtag_to_swd();
        s_select_cache = 0xffffffffu;
        (void)swd_write_dp_checked(DP_ABORT_REG, DP_ABORT_CLEAR);
        sleep_us(100);
    }

    if (state) {
        *state = last_state;
    }
    return false;
}

bool swd_memap_recover(void)
{
    return swd_recover_debug_port();
}

void swd_memap_diag_ap_sequence(uint32_t swclk_hz, uint32_t tar_addr, swd_memap_diag_t *diag)
{
    swd_memap_diag_step_t *step;
    uint8_t ack;
    uint32_t value = 0;
    uint32_t discard = 0;

    if (!diag) {
        return;
    }
    *diag = (swd_memap_diag_t){
        .swclk_hz = swclk_hz,
        .tar_addr = tar_addr,
    };
    s_select_cache = 0xffffffffu;
    s_errors = 0;
    s_debug = (swd_memap_debug_t){0};
    swd_stats_reset();

    swd_host_set_clock(swclk_hz);
    if (tar_addr == SWD_DIAG_HBPROBE_DP_NRST_HIZ) {
        swd_target_reset_release_hiz();
        sleep_ms(2);
    }
    swd_jtag_to_swd();

    step = diag_next_step(diag, "DP_IDCODE");
    ack = retry_read_dp(DP_ABORT_REG, &value);
    diag_capture_swd(step, ack, value, ack == SWD_ACK_OK);
    if (ack != SWD_ACK_OK) {
        return;
    }

    if (tar_addr == SWD_DIAG_HBPROBE_DP ||
        tar_addr == SWD_DIAG_HBPROBE_DP_NRST_HIZ) {
        step = diag_next_step(diag, "DP_CTRL_INIT");
        ack = retry_read_dp(DP_CTRL_STAT, &value);
        diag_capture_swd(step, ack, value, ack == SWD_ACK_OK);
        if (ack != SWD_ACK_OK) {
            return;
        }

        step = diag_next_step(diag, "DP_ABORT_1E");
        ack = retry_write_dp(DP_ABORT_REG, DP_ABORT_CLEAR_STICKY);
        diag_capture_swd(step, ack, DP_ABORT_CLEAR_STICKY, ack == SWD_ACK_OK);
        if (ack != SWD_ACK_OK) {
            return;
        }

        step = diag_next_step(diag, "DP_RDBUFF");
        ack = retry_read_dp(DP_RDBUFF, &discard);
        diag_capture_swd(step, ack, discard, ack == SWD_ACK_OK);
        if (ack != SWD_ACK_OK) {
            return;
        }

        step = diag_next_step(diag, "DP_SELECT_0");
        ack = retry_write_dp(DP_SELECT, 0u);
        s_select_cache = ack == SWD_ACK_OK ? 0u : 0xffffffffu;
        diag_capture_swd(step, ack, 0u, ack == SWD_ACK_OK);
        if (ack != SWD_ACK_OK) {
            return;
        }

        step = diag_next_step(diag, "DP_CTRL_WRITE1");
        ack = retry_write_dp(DP_CTRL_STAT, DP_POWER_REQ_CLEAR_STICKY);
        diag_capture_swd(step, ack, DP_POWER_REQ_CLEAR_STICKY, ack == SWD_ACK_OK);
        if (ack != SWD_ACK_OK) {
            return;
        }

        step = diag_next_step(diag, "DP_CTRL_READ1");
        ack = retry_read_dp(DP_CTRL_STAT, &value);
        diag_capture_swd(step, ack, value,
                         ack == SWD_ACK_OK &&
                             (value & DP_POWER_DEBUG_ACK) == DP_POWER_DEBUG_ACK);
        if (ack != SWD_ACK_OK) {
            return;
        }

        step = diag_next_step(diag, "DP_CTRL_WRITE2");
        ack = retry_write_dp(DP_CTRL_STAT, DP_POWER_REQ);
        diag_capture_swd(step, ack, DP_POWER_REQ, ack == SWD_ACK_OK);
        if (ack != SWD_ACK_OK) {
            return;
        }

        for (uint32_t i = 0; i < 6u; i++) {
            step = diag_next_step(diag, "DP_CTRL_POLL");
            ack = retry_read_dp(DP_CTRL_STAT, &value);
            diag_capture_swd(step, ack, value,
                             ack == SWD_ACK_OK &&
                                 (value & DP_POWER_DEBUG_ACK) == DP_POWER_DEBUG_ACK);
            if (ack != SWD_ACK_OK) {
                return;
            }
        }
        return;
    }

    step = diag_next_step(diag, "DP_ABORT_1F");
    ack = retry_write_dp(DP_ABORT_REG, DP_ABORT_CLEAR);
    diag_capture_swd(step, ack, DP_ABORT_CLEAR, ack == SWD_ACK_OK);
    if (ack != SWD_ACK_OK) {
        return;
    }

    step = diag_next_step(diag, "DP_SELECT_0");
    ack = retry_write_dp(DP_SELECT, 0u);
    s_select_cache = ack == SWD_ACK_OK ? 0u : 0xffffffffu;
    diag_capture_swd(step, ack, 0u, ack == SWD_ACK_OK);
    if (ack != SWD_ACK_OK) {
        return;
    }

    if (tar_addr == 0xfffffffdu) {
        step = diag_next_step(diag, "DP_DBGRESET");
        ack = retry_write_dp(DP_CTRL_STAT, DP_POWER_REQ_DEBUG_RESET);
        diag_capture_swd(step, ack, DP_POWER_REQ_DEBUG_RESET, ack == SWD_ACK_OK);
        if (ack != SWD_ACK_OK) {
            return;
        }

        step = diag_next_step(diag, "DP_CTRL_READ");
        ack = retry_read_dp(DP_CTRL_STAT, &value);
        diag_capture_swd(step, ack, value, ack == SWD_ACK_OK);
        if (ack != SWD_ACK_OK) {
            return;
        }
    }

    step = diag_next_step(diag, "DP_CTRL_WRITE");
    value = tar_addr == 0xfffffffeu ? DP_POWER_REQ_CLEAR_STICKY : DP_POWER_REQ;
    ack = retry_write_dp(DP_CTRL_STAT, value);
    diag_capture_swd(step, ack, value, ack == SWD_ACK_OK);
    if (ack != SWD_ACK_OK) {
        return;
    }

    step = diag_next_step(diag, "DP_CTRL_READ");
    ack = retry_read_dp(DP_CTRL_STAT, &value);
    diag_capture_swd(step, ack, value,
                     ack == SWD_ACK_OK && (value & DP_POWER_DEBUG_ACK) == DP_POWER_DEBUG_ACK);
    if (ack != SWD_ACK_OK) {
        return;
    }
    if (tar_addr == 0xfffffffeu) {
        step = diag_next_step(diag, "DP_CTRL_WRITE2");
        ack = retry_write_dp(DP_CTRL_STAT, DP_POWER_REQ);
        diag_capture_swd(step, ack, DP_POWER_REQ, ack == SWD_ACK_OK);
        if (ack != SWD_ACK_OK) {
            return;
        }
    }
    if (tar_addr == 0xffffffffu || tar_addr == 0xfffffffeu || tar_addr == 0xfffffffdu) {
        for (uint32_t i = 0; i < 6u; i++) {
            step = diag_next_step(diag, "DP_CTRL_POLL");
            ack = retry_read_dp(DP_CTRL_STAT, &value);
            diag_capture_swd(step, ack, value,
                             ack == SWD_ACK_OK &&
                                 (value & DP_POWER_DEBUG_ACK) == DP_POWER_DEBUG_ACK);
            if (ack != SWD_ACK_OK) {
                return;
            }
        }
        return;
    }

    step = diag_next_step(diag, "AP_IDR");
    value = 0;
    if (swd_read_ap(AP_IDR, &value)) {
        diag_capture_swd(step, SWD_ACK_OK, value, swd_known_mem_ap_idr(value));
    } else {
        diag_capture_swd(step, s_debug.last_ap_ack, value, false);
        return;
    }

    step = diag_next_step(diag, "AP_CSW_NOINC");
    if (swd_write_ap(AP_CSW, MEM_AP_CSW_32BIT_NOINC)) {
        diag_capture_swd(step, SWD_ACK_OK, MEM_AP_CSW_32BIT_NOINC, true);
    } else {
        diag_capture_swd(step, s_debug.last_ap_ack, MEM_AP_CSW_32BIT_NOINC, false);
        return;
    }

    step = diag_next_step(diag, "AP_TAR");
    if (swd_write_ap(AP_TAR, tar_addr)) {
        diag_capture_swd(step, SWD_ACK_OK, tar_addr, true);
    } else {
        diag_capture_swd(step, s_debug.last_ap_ack, tar_addr, false);
        return;
    }
}

bool swd_mem_read32(uint32_t addr, uint32_t *value)
{
    if (!swd_write_ap(AP_CSW, MEM_AP_CSW_32BIT_NOINC)) {
        return false;
    }
    if (!swd_write_ap(AP_TAR, addr)) {
        return false;
    }
    return swd_read_ap(AP_DRW, value);
}

bool swd_mem_write32(uint32_t addr, uint32_t value)
{
    if (!swd_write_ap(AP_CSW, MEM_AP_CSW_32BIT_NOINC)) {
        return false;
    }
    if (!swd_write_ap(AP_TAR, addr)) {
        return false;
    }
    if (!swd_write_ap(AP_DRW, value)) {
        return false;
    }
    return swd_flush_ap_write();
}

bool swd_mem_write32_no_flush(uint32_t addr, uint32_t value)
{
    if (!swd_write_ap(AP_CSW, MEM_AP_CSW_32BIT_NOINC)) {
        return false;
    }
    if (!swd_write_ap(AP_TAR, addr)) {
        return false;
    }
    return swd_write_ap(AP_DRW, value);
}

bool swd_mem_write_block32(uint32_t addr, const uint32_t *values, uint32_t word_count)
{
    if (!swd_mem_write_block32_no_flush(addr, values, word_count)) {
        return false;
    }
    return swd_flush_ap_write();
}

bool swd_mem_write_block32_no_flush(uint32_t addr, const uint32_t *values, uint32_t word_count)
{
    if (!swd_mem_write_block32_setup(addr)) {
        return false;
    }
    return swd_mem_write_block32_data_no_flush(addr, values, word_count);
}

bool swd_mem_write_block32_setup(uint32_t addr)
{
    if (!swd_write_ap(AP_CSW, MEM_AP_CSW_32BIT_INC)) {
        return false;
    }
    return swd_write_ap(AP_TAR, addr);
}

bool swd_mem_write_block32_data_no_flush(uint32_t addr, const uint32_t *values, uint32_t word_count)
{
    if (!swd_write_ap_block(AP_DRW, addr, values, word_count)) {
        return false;
    }
    return true;
}

bool swd_mem_read_block32(uint32_t addr, uint32_t *values, uint32_t word_count)
{
    if (!swd_mem_read_block32_setup(addr)) {
        return false;
    }
    return swd_mem_read_block32_data(addr, values, word_count);
}

bool swd_mem_read_block32_setup(uint32_t addr)
{
    if (!swd_write_ap(AP_CSW, MEM_AP_CSW_32BIT_INC)) {
        return false;
    }
    if (!swd_write_ap(AP_TAR, addr)) {
        return false;
    }
    if (!swd_flush_ap_write()) {
        return false;
    }
    return true;
}

bool swd_mem_read_block32_data(uint32_t addr, uint32_t *values, uint32_t word_count)
{
    return swd_read_ap_block(AP_DRW, addr, values, word_count);
}

swd_memap_debug_t swd_memap_debug_get(void)
{
    return s_debug;
}
