#include "swd_host.h"

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/regs/pio.h"
#include "hardware/structs/sio.h"
#include "pico/stdlib.h"
#include "swd_pio.pio.h"

#ifndef SWD_DEBUG_MARKER
#define SWD_DEBUG_MARKER 0
#endif

#ifndef SWD_READ_TXN_5CYC
#define SWD_READ_TXN_5CYC 0
#endif

#define SWD_USE_GPIO_REFERENCE 0
#define SWD_TURNAROUND_CYCLES 1u
#define SWD_IDLE_CYCLES 1u
#define SWD_TX_PIO_CYCLES 4.0f
#define SWD_RX_PIO_CYCLES 4.0f
#define SWD_REQACK_PIO_CYCLES 4.0f
#define SWD_WDATA_PIO_CYCLES 2.0f
#if SWD_READ_TXN_5CYC
#define SWD_RTXN_PIO_CYCLES 5.0f
#define SWD_RTXN_PIO_CYCLES_INT 5u
#define SWD_RTXN_PROGRAM swd_read_txn_5cyc_program
#define SWD_RTXN_PROGRAM_GET_DEFAULT_CONFIG swd_read_txn_5cyc_program_get_default_config
#else
#define SWD_RTXN_PIO_CYCLES 6.0f
#define SWD_RTXN_PIO_CYCLES_INT 6u
#define SWD_RTXN_PROGRAM swd_read_txn_program
#define SWD_RTXN_PROGRAM_GET_DEFAULT_CONFIG swd_read_txn_program_get_default_config
#endif
#define SWD_TX_PIO_CYCLES_INT 4u
#define SWD_RX_PIO_CYCLES_INT 4u
#define SWD_REQACK_PIO_CYCLES_INT 4u
#define SWD_WDATA_PIO_CYCLES_INT 2u
#define SWD_READ_BURST_DMA_MAX SWD_DAP_TRANSFER_BLOCK_READ_WORD_MAX
#define SWD_READ_BURST_TIMEOUT_US 2000u

#define DP_ABORT 0x00u
#define SWDIO_MASK (1u << SWDIO_PIN)
#define SWCLK_MASK (1u << SWCLK_PIN)
#define SWDIO_TEST_MASK (1u << SWDIO_TEST_PIN)
#define SWD_DEBUG_MARKER_MASK (1u << SWD_DEBUG_MARKER_PIN)
#define NRST_PULL_MASK (1u << NRST_PULL_PIN)
#define NRST_MASK (1u << NRST_PIN)
#define FAKE_ACK_STATUS_OK 0x4f4b0000u
#define FAKE_ACK_STATUS_TIMEOUT_BASE 0x544f0000u

static PIO s_pio = pio0;
static PIO s_wdata_pio = pio1;
static PIO s_rtxn_pio = pio2;
static uint s_tx_sm = 0;
static uint s_rx_sm = 1;
static uint s_reqack_sm = 2;
static uint s_rx_data_sm = 3;
static uint s_wdata_sm = 0;
static uint s_rtxn_sm = 0;
static uint s_fake_ack_sm = 1;
static uint s_tx_offset;
static uint s_rx_offset;
static uint s_reqack_offset;
static uint s_wdata_offset;
static uint s_rtxn_offset;
static uint s_fake_ack_offset;
static pio_sm_config s_tx_config;
static pio_sm_config s_rx_config;
static pio_sm_config s_rx_data_config;
static pio_sm_config s_reqack_config;
static pio_sm_config s_wdata_config;
static pio_sm_config s_rtxn_config;
static pio_sm_config s_fake_ack_config;
static bool s_configs_ready;
static swd_stats_t s_stats;
static swd_debug_t s_debug;
static uint32_t s_gpio_delay_cycles;
static bool s_reset_ready;
static bool s_debug_marker_level;
static swd_clock_info_t s_clock_info;
static uint32_t s_read_burst_raw[SWD_READ_BURST_DMA_MAX * 2u];

static uint32_t parity32(uint32_t value)
{
    value ^= value >> 16;
    value ^= value >> 8;
    value ^= value >> 4;
    value &= 0xfu;
    return (0x6996u >> value) & 1u;
}

static uint8_t make_request(bool ap, bool read, uint8_t addr)
{
    uint8_t a2 = (addr >> 2) & 1u;
    uint8_t a3 = (addr >> 3) & 1u;
    uint8_t parity = (ap ? 1u : 0u) ^ (read ? 1u : 0u) ^ a2 ^ a3;

    return (uint8_t)(1u |
        ((ap ? 1u : 0u) << 1) |
        ((read ? 1u : 0u) << 2) |
        (a2 << 3) |
        (a3 << 4) |
        (parity << 5) |
        (1u << 7));
}

static void wait_pio_irq(PIO pio, uint irq_index)
{
    while (!pio_interrupt_get(pio, irq_index)) {
        tight_loop_contents();
    }
    pio_interrupt_clear(pio, irq_index);
}

static uint wait_pio_irq_mask(PIO pio, uint32_t irq_mask)
{
    while ((pio->irq & irq_mask) == 0u) {
        tight_loop_contents();
    }
    uint32_t pending = pio->irq & irq_mask;

    return (uint)__builtin_ctz(pending);
}

static void wait_irq(uint irq_index)
{
    wait_pio_irq(s_pio, irq_index);
}

static inline void swd_debug_marker_init(void)
{
    gpio_set_function(SWD_DEBUG_MARKER_PIN, GPIO_FUNC_SIO);
    gpio_disable_pulls(SWD_DEBUG_MARKER_PIN);
    sio_hw->gpio_clr = SWD_DEBUG_MARKER_MASK;
    gpio_set_dir(SWD_DEBUG_MARKER_PIN, GPIO_OUT);
    s_debug_marker_level = false;
}

static inline void swd_debug_marker_set(bool high)
{
#if SWD_DEBUG_MARKER
    s_debug_marker_level = high;
    if (high) {
        sio_hw->gpio_set = SWD_DEBUG_MARKER_MASK;
    } else {
        sio_hw->gpio_clr = SWD_DEBUG_MARKER_MASK;
    }
#else
    (void)high;
#endif
}

void swd_debug_marker_reset(void)
{
    swd_debug_marker_init();
}

void swd_debug_marker_toggle(void)
{
    s_debug_marker_level = !s_debug_marker_level;
    if (s_debug_marker_level) {
        sio_hw->gpio_set = SWD_DEBUG_MARKER_MASK;
    } else {
        sio_hw->gpio_clr = SWD_DEBUG_MARKER_MASK;
    }
}

static inline void gpio_delay_half_period(void)
{
    if (s_gpio_delay_cycles) {
        busy_wait_at_least_cycles(s_gpio_delay_cycles);
    }
}

static inline void gpio_swdio_out(void)
{
    gpio_set_dir(SWDIO_PIN, GPIO_OUT);
}

static inline void gpio_swdio_in(void)
{
    gpio_set_dir(SWDIO_PIN, GPIO_IN);
}

static inline void gpio_write_bit(uint32_t bit)
{
    if (bit) {
        sio_hw->gpio_set = SWDIO_MASK;
    } else {
        sio_hw->gpio_clr = SWDIO_MASK;
    }

    gpio_delay_half_period();
    sio_hw->gpio_clr = SWCLK_MASK;
    gpio_delay_half_period();
    sio_hw->gpio_set = SWCLK_MASK;
    gpio_delay_half_period();
}

static inline uint32_t gpio_read_bit(void)
{
    uint32_t bit;

    sio_hw->gpio_clr = SWCLK_MASK;
    gpio_delay_half_period();
    bit = gpio_get(SWDIO_PIN) ? 1u : 0u;
    sio_hw->gpio_set = SWCLK_MASK;
    gpio_delay_half_period();

    return bit;
}

#if !SWD_USE_GPIO_REFERENCE
static uint32_t pio_div256_from_float(float div)
{
    uint32_t div_int;
    uint8_t div_frac8;

    pio_calculate_clkdiv8_from_float(div, &div_int, &div_frac8);
    return div_int * 256u + div_frac8;
}

static uint32_t pio_effective_hz(uint32_t sys_hz, uint32_t cycles, uint32_t div256)
{
    if (cycles == 0u || div256 == 0u) {
        return 0u;
    }
    return (uint32_t)(((uint64_t)sys_hz * 256u) / ((uint64_t)cycles * div256));
}

static float pio_div_for_cycles(uint32_t sys_hz, uint32_t swclk_hz, float cycles)
{
    float div = (float)sys_hz / ((float)swclk_hz * cycles);

    return div < 1.0f ? 1.0f : div;
}

static inline void pio_release_pindirs(uint sm)
{
    pio_sm_set_pindirs_with_mask(s_pio, sm, 0u, SWCLK_MASK | SWDIO_MASK);
}

static inline void pio_set_tx_pindirs(bool swdio_out)
{
    uint32_t mask = SWCLK_MASK | SWDIO_MASK;
    uint32_t dirs = SWCLK_MASK | (swdio_out ? SWDIO_MASK : 0u);

    pio_sm_set_pindirs_with_mask(s_pio, s_tx_sm, dirs, mask);
}

static inline void pio_set_rx_pindirs(void)
{
    pio_sm_set_pindirs_with_mask(s_pio, s_rx_sm, SWCLK_MASK, SWCLK_MASK | SWDIO_MASK);
}

static inline void pio_set_reqack_pindirs(void)
{
    pio_sm_set_pindirs_with_mask(s_pio, s_reqack_sm, SWCLK_MASK | SWDIO_MASK, SWCLK_MASK | SWDIO_MASK);
}

static inline void pio_set_wdata_pindirs(void)
{
    pio_sm_set_pindirs_with_mask(s_wdata_pio, s_wdata_sm, SWCLK_MASK, SWCLK_MASK | SWDIO_MASK);
}

static inline void pio_select_main_pio(void)
{
    pio_gpio_init(s_pio, SWDIO_PIN);
    pio_gpio_init(s_pio, SWCLK_PIN);
}

static inline void pio_select_wdata_pio(void)
{
    pio_gpio_init(s_wdata_pio, SWDIO_PIN);
    pio_gpio_init(s_wdata_pio, SWCLK_PIN);
}

static inline void pio_select_rtxn_pio(void)
{
    pio_gpio_init(s_rtxn_pio, SWDIO_PIN);
    pio_gpio_init(s_rtxn_pio, SWCLK_PIN);
}

static inline void pio_bypass_swdio_input_sync(PIO pio)
{
    uint gpio_base = pio_get_gpio_base(pio);

    if (SWDIO_PIN >= gpio_base && SWDIO_PIN < gpio_base + 32u) {
        pio->input_sync_bypass |= 1u << (SWDIO_PIN - gpio_base);
    }
}

static inline uint32_t pio_txstall_mask(uint sm)
{
    return 1u << (PIO_FDEBUG_TXSTALL_LSB + sm);
}

static inline void pio_clear_txstall(PIO pio, uint sm)
{
    pio->fdebug = pio_txstall_mask(sm);
}

static inline void pio_wait_txstall(PIO pio, uint sm)
{
    uint32_t mask = pio_txstall_mask(sm);

    while (!(pio->fdebug & mask)) {
        tight_loop_contents();
    }
    pio->fdebug = mask;
}

static void pio_prepare_swd_state_machines(void)
{
    pio_sm_set_enabled(s_pio, s_tx_sm, false);
    pio_sm_set_enabled(s_pio, s_rx_sm, false);
    pio_sm_set_enabled(s_pio, s_reqack_sm, false);
    pio_sm_set_enabled(s_pio, s_rx_data_sm, false);
    pio_sm_set_enabled(s_wdata_pio, s_wdata_sm, false);
    pio_sm_set_enabled(s_rtxn_pio, s_rtxn_sm, false);

    pio_sm_init(s_pio, s_tx_sm, s_tx_offset, &s_tx_config);
    pio_sm_init(s_pio, s_rx_sm, s_rx_offset, &s_rx_config);
    pio_sm_init(s_pio, s_reqack_sm, s_reqack_offset, &s_reqack_config);
    pio_sm_init(s_pio, s_rx_data_sm, s_rx_offset, &s_rx_data_config);
    pio_sm_init(s_wdata_pio, s_wdata_sm,
        s_wdata_offset + swd_write_txn_wrap_target, &s_wdata_config);
    pio_sm_init(s_rtxn_pio, s_rtxn_sm, s_rtxn_offset, &s_rtxn_config);

    pio_interrupt_clear(s_pio, 0);
    pio_interrupt_clear(s_pio, 1);
    pio_interrupt_clear(s_pio, 2);
    pio_interrupt_clear(s_wdata_pio, 0);
    pio_interrupt_clear(s_wdata_pio, 1);
    pio_interrupt_clear(s_wdata_pio, 2);
    pio_interrupt_clear(s_rtxn_pio, 0);
    pio_clear_txstall(s_pio, s_tx_sm);
    pio_clear_txstall(s_pio, s_rx_sm);
    pio_clear_txstall(s_pio, s_reqack_sm);
    pio_clear_txstall(s_pio, s_rx_data_sm);
    pio_clear_txstall(s_wdata_pio, s_wdata_sm);
    pio_clear_txstall(s_rtxn_pio, s_rtxn_sm);

    pio_release_pindirs(s_tx_sm);
    pio_release_pindirs(s_rx_sm);
    pio_release_pindirs(s_reqack_sm);
    pio_sm_set_pindirs_with_mask(s_pio, s_rx_data_sm, 0u, SWCLK_MASK | SWDIO_MASK);
    pio_sm_set_pindirs_with_mask(s_wdata_pio, s_wdata_sm, 0u, SWCLK_MASK | SWDIO_MASK);
    pio_sm_set_pindirs_with_mask(s_rtxn_pio, s_rtxn_sm, 0u, SWCLK_MASK | SWDIO_MASK);
    pio_select_main_pio();
}
#endif

static void pio_configure_rtxn_program(void)
{
    s_rtxn_config = SWD_RTXN_PROGRAM_GET_DEFAULT_CONFIG(s_rtxn_offset);
    sm_config_set_out_pins(&s_rtxn_config, SWDIO_PIN, 1);
    sm_config_set_in_pins(&s_rtxn_config, SWDIO_PIN);
    sm_config_set_set_pins(&s_rtxn_config, SWDIO_PIN, 1);
    sm_config_set_sideset_pins(&s_rtxn_config, SWCLK_PIN);
    sm_config_set_jmp_pin(&s_rtxn_config, SWDIO_PIN);
    sm_config_set_out_shift(&s_rtxn_config, true, false, 32);
    sm_config_set_in_shift(&s_rtxn_config, true, false, 32);
}

static void fake_pio_restore_rtxn_program(void)
{
    pio_sm_set_enabled(s_rtxn_pio, s_rtxn_sm, false);
    pio_sm_set_enabled(s_rtxn_pio, s_fake_ack_sm, false);
    pio_clear_instruction_memory(s_rtxn_pio);
    s_rtxn_offset = pio_add_program(s_rtxn_pio, &SWD_RTXN_PROGRAM);
    pio_configure_rtxn_program();
    pio_sm_init(s_rtxn_pio, s_rtxn_sm, s_rtxn_offset, &s_rtxn_config);
    pio_sm_set_pindirs_with_mask(s_rtxn_pio, s_rtxn_sm, 0u, SWCLK_MASK | SWDIO_MASK);
    gpio_set_function(SWDIO_TEST_PIN, GPIO_FUNC_SIO);
    gpio_set_input_enabled(SWDIO_TEST_PIN, true);
    gpio_disable_pulls(SWDIO_TEST_PIN);
    gpio_set_dir(SWDIO_TEST_PIN, GPIO_IN);
}

static bool fake_pio_arm_ack_ok(void)
{
    pio_sm_set_enabled(s_rtxn_pio, s_rtxn_sm, false);
    pio_sm_set_enabled(s_rtxn_pio, s_fake_ack_sm, false);
    pio_clear_instruction_memory(s_rtxn_pio);
    s_fake_ack_offset = pio_add_program(s_rtxn_pio, &swd_fake_ack_ok_program);
    s_fake_ack_config = swd_fake_ack_ok_program_get_default_config(s_fake_ack_offset);
    sm_config_set_set_pins(&s_fake_ack_config, SWDIO_TEST_PIN, 1);
    sm_config_set_jmp_pin(&s_fake_ack_config, SWCLK_PIN);
    sm_config_set_clkdiv(&s_fake_ack_config, 1.0f);

    pio_gpio_init(s_rtxn_pio, SWDIO_TEST_PIN);
    gpio_set_input_enabled(SWCLK_PIN, true);
    gpio_set_input_enabled(SWDIO_TEST_PIN, true);
    gpio_disable_pulls(SWDIO_TEST_PIN);
    pio_interrupt_clear(s_rtxn_pio, 3);
    pio_sm_init(s_rtxn_pio, s_fake_ack_sm, s_fake_ack_offset, &s_fake_ack_config);
    pio_sm_set_pindirs_with_mask(s_rtxn_pio, s_fake_ack_sm, 0u, SWDIO_TEST_MASK);
    pio_sm_set_enabled(s_rtxn_pio, s_fake_ack_sm, true);

    if (pio_sm_is_tx_fifo_full(s_rtxn_pio, s_fake_ack_sm)) {
        return false;
    }
    pio_sm_put(s_rtxn_pio, s_fake_ack_sm, 8u);
    return true;
}

static uint32_t fake_pio_wait_status(void)
{
    absolute_time_t deadline = make_timeout_time_us(10000u);

    while (!pio_interrupt_get(s_rtxn_pio, 3)) {
        if (absolute_time_diff_us(get_absolute_time(), deadline) <= 0) {
            return FAKE_ACK_STATUS_TIMEOUT_BASE | 0x0fffu;
        }
        tight_loop_contents();
    }

    pio_interrupt_clear(s_rtxn_pio, 3);
    return FAKE_ACK_STATUS_OK | 9u;
}

static void swd_tx_bits(uint32_t bits, uint32_t count)
{
#if SWD_USE_GPIO_REFERENCE
    gpio_swdio_out();
    while (count--) {
        gpio_write_bit(bits & 1u);
        bits >>= 1;
    }
#else
    pio_select_main_pio();

    while (count) {
        uint32_t n = count > 32u ? 32u : count;
        uint32_t mask = n == 32u ? 0xffffffffu : ((1u << n) - 1u);
        uint32_t pins = SWCLK_MASK | ((bits & 1u) ? SWDIO_MASK : 0u);

        pio_sm_set_enabled(s_pio, s_tx_sm, false);
        pio_release_pindirs(s_tx_sm);
        pio_interrupt_clear(s_pio, 0);
        pio_clear_txstall(s_pio, s_tx_sm);
        pio_sm_set_pins_with_mask(s_pio, s_tx_sm, pins, SWCLK_MASK | SWDIO_MASK);
        pio_set_tx_pindirs(true);
        pio_sm_set_enabled(s_pio, s_tx_sm, true);
        pio_sm_put_blocking(s_pio, s_tx_sm, n - 1u);
        pio_sm_put_blocking(s_pio, s_tx_sm, bits & mask);
        wait_irq(0);
        pio_wait_txstall(s_pio, s_tx_sm);
        pio_sm_set_enabled(s_pio, s_tx_sm, false);
        pio_release_pindirs(s_tx_sm);

        if (n == 32u) {
            bits = 0;
        } else {
            bits >>= n;
        }
        count -= n;
    }
#endif
}

static uint32_t swd_rx_bits(uint32_t count)
{
    uint32_t result = 0;
    uint32_t shift = 0;

#if SWD_USE_GPIO_REFERENCE
    gpio_swdio_in();
    while (count--) {
        result |= gpio_read_bit() << shift;
        shift++;
    }
    return result;
#else
    pio_select_main_pio();

    while (count) {
        uint32_t n = count > 32u ? 32u : count;
        uint32_t raw;

        pio_sm_set_enabled(s_pio, s_rx_sm, false);
        pio_release_pindirs(s_rx_sm);
        pio_interrupt_clear(s_pio, 1);
        pio_clear_txstall(s_pio, s_rx_sm);
        pio_sm_set_pins_with_mask(s_pio, s_rx_sm, SWCLK_MASK, SWCLK_MASK);
        pio_set_rx_pindirs();
        pio_sm_set_enabled(s_pio, s_rx_sm, true);
        pio_sm_put_blocking(s_pio, s_rx_sm, n - 1u);
        wait_irq(1);
        raw = pio_sm_get_blocking(s_pio, s_rx_sm);
        pio_wait_txstall(s_pio, s_rx_sm);
        pio_sm_set_enabled(s_pio, s_rx_sm, false);
        pio_release_pindirs(s_rx_sm);
        if (n < 32u) {
            raw >>= (32u - n);
        }

        result |= raw << shift;
        shift += n;
        count -= n;
    }
    return result;
#endif
}

static void swd_turnaround_to_target(void);

static uint8_t swd_request_ack(bool ap, bool read, uint8_t addr)
{
#if SWD_USE_GPIO_REFERENCE
    swd_debug_marker_set(true);
    swd_tx_bits(make_request(ap, read, addr), 8u);
    swd_turnaround_to_target();
    uint8_t ack = (uint8_t)swd_rx_bits(3u);
    swd_debug_marker_set(false);
    return ack;
#else
    uint32_t raw;

    swd_debug_marker_set(true);
    pio_select_main_pio();

    pio_sm_set_enabled(s_pio, s_reqack_sm, false);
    pio_release_pindirs(s_reqack_sm);
    pio_interrupt_clear(s_pio, 2);
    pio_clear_txstall(s_pio, s_reqack_sm);
    pio_sm_set_pins_with_mask(s_pio, s_reqack_sm, SWCLK_MASK | SWDIO_MASK, SWCLK_MASK | SWDIO_MASK);
    pio_set_reqack_pindirs();
    pio_sm_set_enabled(s_pio, s_reqack_sm, true);
    pio_sm_put_blocking(s_pio, s_reqack_sm, make_request(ap, read, addr));
    wait_irq(2);
    raw = pio_sm_get_blocking(s_pio, s_reqack_sm);
    pio_wait_txstall(s_pio, s_reqack_sm);
    pio_sm_set_enabled(s_pio, s_reqack_sm, false);
    pio_release_pindirs(s_reqack_sm);
    swd_debug_marker_set(false);

    raw >>= 28;
    return (uint8_t)((raw >> 1) & 0x7u);
#endif
}

static void swd_read_data_parity_turn(uint32_t *value, uint32_t *parity);

static uint8_t swd_read_request_data32(bool ap, uint8_t addr, uint32_t *data, uint32_t *parity)
{
#if SWD_USE_GPIO_REFERENCE
    uint8_t ack = swd_request_ack(ap, true, addr);

    if (ack == SWD_ACK_OK && data) {
        *data = swd_rx_bits(32u);
    }
    if (ack == SWD_ACK_OK && parity) {
        *parity = swd_rx_bits(2u) & 1u;
    }
    return ack;
#else
    uint8_t ack = swd_request_ack(ap, true, addr);
    if (ack == SWD_ACK_OK) {
        swd_read_data_parity_turn(data, parity);
    }
    return ack;
#endif
}

static void swd_turnaround_to_target(void)
{
#if SWD_USE_GPIO_REFERENCE
    gpio_swdio_in();
    sio_hw->gpio_clr = SWCLK_MASK;
    gpio_delay_half_period();
    sio_hw->gpio_set = SWCLK_MASK;
    gpio_delay_half_period();
#else
    (void)swd_rx_bits(SWD_TURNAROUND_CYCLES);
#endif
}

static void swd_turnaround_to_host(void)
{
#if SWD_USE_GPIO_REFERENCE
    sio_hw->gpio_clr = SWCLK_MASK;
    gpio_delay_half_period();
    sio_hw->gpio_set = SWCLK_MASK;
    gpio_delay_half_period();
#else
    (void)swd_rx_bits(SWD_TURNAROUND_CYCLES);
#endif
}

static void swd_read_data_parity_turn(uint32_t *value, uint32_t *parity)
{
#if SWD_USE_GPIO_REFERENCE
    uint32_t data = 0;
    uint32_t bit_parity;

    swd_debug_marker_set(true);
    gpio_swdio_in();
    for (uint32_t i = 0; i < 32u; i++) {
        data |= gpio_read_bit() << i;
    }
    bit_parity = gpio_read_bit();
    (void)gpio_read_bit();
    swd_debug_marker_set(false);

    if (value) {
        *value = data;
    }
    if (parity) {
        *parity = bit_parity;
    }
#else
    uint32_t data_raw;
    uint32_t extra_raw;

    swd_debug_marker_set(true);
    pio_select_main_pio();

    pio_sm_set_enabled(s_pio, s_rx_data_sm, false);
    pio_sm_set_pindirs_with_mask(s_pio, s_rx_data_sm, 0u, SWCLK_MASK | SWDIO_MASK);
    pio_interrupt_clear(s_pio, 1);
    pio_clear_txstall(s_pio, s_rx_data_sm);
    pio_sm_set_pins_with_mask(s_pio, s_rx_data_sm, SWCLK_MASK, SWCLK_MASK);
    pio_sm_set_pindirs_with_mask(s_pio, s_rx_data_sm, SWCLK_MASK, SWCLK_MASK | SWDIO_MASK);
    pio_sm_set_enabled(s_pio, s_rx_data_sm, true);
    pio_sm_put_blocking(s_pio, s_rx_data_sm, 33u);
    wait_irq(1);
    data_raw = pio_sm_get_blocking(s_pio, s_rx_data_sm);
    extra_raw = pio_sm_get_blocking(s_pio, s_rx_data_sm);
    pio_wait_txstall(s_pio, s_rx_data_sm);
    pio_sm_set_enabled(s_pio, s_rx_data_sm, false);
    pio_sm_set_pindirs_with_mask(s_pio, s_rx_data_sm, 0u, SWCLK_MASK | SWDIO_MASK);
    swd_debug_marker_set(false);

    extra_raw >>= 30;
    if (value) {
        *value = data_raw;
    }
    if (parity) {
        *parity = extra_raw & 1u;
    }
#endif
}

static void swd_write_turnaround_data_parity(uint32_t data);

#if !SWD_USE_GPIO_REFERENCE
static bool pio_sm_put_checked(PIO pio, uint sm, uint32_t value, uint32_t fail_mask)
{
    if (pio->irq & fail_mask) {
        return false;
    }
    while (pio_sm_is_tx_fifo_full(pio, sm)) {
        if (pio->irq & fail_mask) {
            return false;
        }
        tight_loop_contents();
    }
    pio_sm_put(pio, sm, value);
    return true;
}

static swd_burst_result_t swd_write_pio_burst(uint32_t request, const uint32_t *data, uint32_t count)
{
    swd_burst_result_t result = {
        .transferred = 0,
        .ack = SWD_ACK_OK,
    };
    uint32_t pins = SWCLK_MASK | ((request & 1u) ? SWDIO_MASK : 0u);
    uint irq_index;

    if (count == 0u) {
        return result;
    }
    if (!data) {
        result.ack = 0u;
        s_stats.ack_protocol++;
        return result;
    }

    swd_debug_marker_set(true);
    pio_sm_set_enabled(s_wdata_pio, s_wdata_sm, false);
    pio_sm_init(s_wdata_pio, s_wdata_sm,
        s_wdata_offset + swd_write_txn_wrap_target, &s_wdata_config);
    pio_sm_clear_fifos(s_wdata_pio, s_wdata_sm);
    pio_sm_set_pindirs_with_mask(s_wdata_pio, s_wdata_sm, 0u, SWCLK_MASK | SWDIO_MASK);
    pio_interrupt_clear(s_wdata_pio, 0);
    pio_interrupt_clear(s_wdata_pio, 1);
    pio_interrupt_clear(s_wdata_pio, 2);
    pio_clear_txstall(s_wdata_pio, s_wdata_sm);
    pio_sm_set_pins_with_mask(s_wdata_pio, s_wdata_sm, pins, SWCLK_MASK | SWDIO_MASK);
    pio_sm_set_pindirs_with_mask(s_wdata_pio, s_wdata_sm,
        SWCLK_MASK | SWDIO_MASK, SWCLK_MASK | SWDIO_MASK);
    pio_select_wdata_pio();
    pio_sm_set_enabled(s_wdata_pio, s_wdata_sm, true);

    if (!pio_sm_put_checked(s_wdata_pio, s_wdata_sm, count - 1u, 1u << 1)) {
        result.ack = SWD_ACK_WAIT;
    }
    if (result.ack == SWD_ACK_OK &&
        !pio_sm_put_checked(s_wdata_pio, s_wdata_sm, request, 1u << 1)) {
        result.ack = SWD_ACK_WAIT;
    }

    for (uint32_t i = 0; result.ack == SWD_ACK_OK && i < count; i++) {
        uint32_t bit_parity = parity32(data[i]);

        if (!pio_sm_put_checked(s_wdata_pio, s_wdata_sm, data[i], 1u << 1) ||
            !pio_sm_put_checked(s_wdata_pio, s_wdata_sm, bit_parity, 1u << 1)) {
            result.ack = SWD_ACK_WAIT;
            break;
        }
    }

    if (result.ack == SWD_ACK_OK) {
        irq_index = wait_pio_irq_mask(s_wdata_pio, (1u << 0) | (1u << 1));
    } else {
        while (!pio_interrupt_get(s_wdata_pio, 1)) {
            tight_loop_contents();
        }
        irq_index = 1u;
    }

    if (irq_index == 0u) {
        result.transferred = count;
        result.ack = SWD_ACK_OK;
        pio_wait_txstall(s_wdata_pio, s_wdata_sm);
    } else {
        uint32_t remaining = count - 1u;

        if (!pio_sm_is_rx_fifo_empty(s_wdata_pio, s_wdata_sm)) {
            remaining = pio_sm_get_blocking(s_wdata_pio, s_wdata_sm);
        }
        result.transferred = remaining < count ? (count - 1u - remaining) : 0u;
        result.ack = 0u;
    }

    pio_sm_set_enabled(s_wdata_pio, s_wdata_sm, false);
    pio_interrupt_clear(s_wdata_pio, 0);
    pio_interrupt_clear(s_wdata_pio, 1);
    pio_sm_clear_fifos(s_wdata_pio, s_wdata_sm);
    pio_sm_set_pindirs_with_mask(s_wdata_pio, s_wdata_sm, 0u, SWCLK_MASK | SWDIO_MASK);
    pio_select_main_pio();
    swd_debug_marker_set(false);

    if (result.transferred) {
        s_stats.ack_ok += result.transferred;
        s_debug.data = data[result.transferred - 1u];
        s_debug.expected_parity = parity32(s_debug.data);
    } else {
        s_debug.data = data[0];
        s_debug.expected_parity = parity32(data[0]);
    }
    s_debug.ack = result.ack;
    s_debug.parity = 0;

    if (result.ack != SWD_ACK_OK) {
        if (result.ack == SWD_ACK_WAIT) {
            s_stats.ack_wait++;
        } else if (result.ack == SWD_ACK_FAULT) {
            s_stats.ack_fault++;
        } else {
            s_stats.ack_protocol++;
        }
    }

    return result;
}
#endif

static uint8_t swd_write_request_data32(bool ap, uint8_t addr, uint32_t data)
{
    uint32_t bit_parity = parity32(data);
    uint8_t ack = swd_request_ack(ap, false, addr);

#if SWD_USE_GPIO_REFERENCE
    if (ack == SWD_ACK_OK) {
        swd_write_turnaround_data_parity(data);
    }
#else
    if (ack == SWD_ACK_OK) {
        swd_turnaround_to_host();
        swd_tx_bits(data, 32u);
        swd_tx_bits(bit_parity, 1u);
    }
#endif
    return ack;
}

static void swd_write_turnaround_data_parity(uint32_t data)
{
    uint32_t bit_parity = parity32(data);

#if SWD_USE_GPIO_REFERENCE
    swd_debug_marker_set(true);
    gpio_swdio_in();
    sio_hw->gpio_clr = SWCLK_MASK;
    gpio_delay_half_period();
    sio_hw->gpio_set = SWCLK_MASK;
    gpio_delay_half_period();
    gpio_swdio_out();
    for (uint32_t i = 0; i < 32u; i++) {
        gpio_write_bit((data >> i) & 1u);
    }
    gpio_write_bit(bit_parity);
    swd_debug_marker_set(false);
#else
    swd_debug_marker_set(true);
    pio_sm_set_enabled(s_wdata_pio, s_wdata_sm, false);
    pio_sm_set_pindirs_with_mask(s_wdata_pio, s_wdata_sm, 0u, SWCLK_MASK | SWDIO_MASK);
    pio_interrupt_clear(s_wdata_pio, 0);
    pio_clear_txstall(s_wdata_pio, s_wdata_sm);
    pio_select_wdata_pio();
    pio_sm_set_pins_with_mask(s_wdata_pio, s_wdata_sm, SWCLK_MASK, SWCLK_MASK);
    pio_set_wdata_pindirs();
    pio_sm_set_enabled(s_wdata_pio, s_wdata_sm, true);
    pio_sm_put_blocking(s_wdata_pio, s_wdata_sm, data);
    pio_sm_put_blocking(s_wdata_pio, s_wdata_sm, bit_parity);
    wait_pio_irq(s_wdata_pio, 0);
    pio_wait_txstall(s_wdata_pio, s_wdata_sm);
    pio_sm_set_enabled(s_wdata_pio, s_wdata_sm, false);
    pio_sm_set_pindirs_with_mask(s_wdata_pio, s_wdata_sm, 0u, SWCLK_MASK | SWDIO_MASK);
    pio_select_main_pio();
    swd_debug_marker_set(false);
#endif
}

static void swd_idle(void)
{
    if (SWD_IDLE_CYCLES) {
        swd_tx_bits(0u, SWD_IDLE_CYCLES);
    }
#if SWD_USE_GPIO_REFERENCE
    gpio_swdio_out();
    sio_hw->gpio_set = SWDIO_MASK;
#endif
}

void swd_host_set_clock(uint32_t swclk_hz)
{
    uint32_t sys_hz = clock_get_hz(clk_sys);
#if SWD_USE_GPIO_REFERENCE
    uint32_t half_cycles = sys_hz / (swclk_hz * 2u);

    s_gpio_delay_cycles = half_cycles > 12u ? half_cycles - 12u : 0u;
    s_clock_info = (swd_clock_info_t){
        .requested_hz = swclk_hz,
        .sys_hz = sys_hz,
        .tx_cycles = 0,
        .rx_cycles = 0,
        .reqack_cycles = 0,
        .wdata_cycles = 0,
        .rtxn_cycles = 0,
        .tx_hz = swclk_hz,
        .rx_hz = swclk_hz,
        .reqack_hz = swclk_hz,
        .wdata_hz = swclk_hz,
        .rtxn_hz = swclk_hz,
    };
#else
    float tx_div = pio_div_for_cycles(sys_hz, swclk_hz, SWD_TX_PIO_CYCLES);
    float rx_div = pio_div_for_cycles(sys_hz, swclk_hz, SWD_RX_PIO_CYCLES);
    float reqack_div = pio_div_for_cycles(sys_hz, swclk_hz, SWD_REQACK_PIO_CYCLES);
    float wdata_div = pio_div_for_cycles(sys_hz, swclk_hz, SWD_WDATA_PIO_CYCLES);
    float rtxn_div = pio_div_for_cycles(sys_hz, swclk_hz, SWD_RTXN_PIO_CYCLES);

    swd_host_calc_clock_info(swclk_hz, &s_clock_info);

    if (s_configs_ready) {
        sm_config_set_clkdiv(&s_tx_config, tx_div);
        sm_config_set_clkdiv(&s_rx_config, rx_div);
        sm_config_set_clkdiv(&s_rx_data_config, rx_div);
        sm_config_set_clkdiv(&s_reqack_config, reqack_div);
        sm_config_set_clkdiv(&s_wdata_config, wdata_div);
        sm_config_set_clkdiv(&s_rtxn_config, rtxn_div);
    }

    pio_sm_set_clkdiv(s_pio, s_tx_sm, tx_div);
    pio_sm_set_clkdiv(s_pio, s_rx_sm, rx_div);
    pio_sm_set_clkdiv(s_pio, s_rx_data_sm, rx_div);
    pio_sm_set_clkdiv(s_pio, s_reqack_sm, reqack_div);
    pio_sm_set_clkdiv(s_wdata_pio, s_wdata_sm, wdata_div);
    pio_sm_set_clkdiv(s_rtxn_pio, s_rtxn_sm, rtxn_div);
#endif
}

void swd_host_calc_clock_info(uint32_t swclk_hz, swd_clock_info_t *info)
{
    uint32_t sys_hz = clock_get_hz(clk_sys);

    if (!info) {
        return;
    }

#if SWD_USE_GPIO_REFERENCE
    *info = (swd_clock_info_t){
        .requested_hz = swclk_hz,
        .sys_hz = sys_hz,
        .tx_cycles = 0,
        .rx_cycles = 0,
        .reqack_cycles = 0,
        .wdata_cycles = 0,
        .rtxn_cycles = 0,
        .tx_hz = swclk_hz,
        .rx_hz = swclk_hz,
        .reqack_hz = swclk_hz,
        .wdata_hz = swclk_hz,
        .rtxn_hz = swclk_hz,
    };
#else
    info->requested_hz = swclk_hz;
    info->sys_hz = sys_hz;
    info->tx_cycles = SWD_TX_PIO_CYCLES_INT;
    info->rx_cycles = SWD_RX_PIO_CYCLES_INT;
    info->reqack_cycles = SWD_REQACK_PIO_CYCLES_INT;
    info->wdata_cycles = SWD_WDATA_PIO_CYCLES_INT;
    info->rtxn_cycles = SWD_RTXN_PIO_CYCLES_INT;
    info->tx_div256 = pio_div256_from_float(
        pio_div_for_cycles(sys_hz, swclk_hz, SWD_TX_PIO_CYCLES));
    info->rx_div256 = pio_div256_from_float(
        pio_div_for_cycles(sys_hz, swclk_hz, SWD_RX_PIO_CYCLES));
    info->reqack_div256 = pio_div256_from_float(
        pio_div_for_cycles(sys_hz, swclk_hz, SWD_REQACK_PIO_CYCLES));
    info->wdata_div256 = pio_div256_from_float(
        pio_div_for_cycles(sys_hz, swclk_hz, SWD_WDATA_PIO_CYCLES));
    info->rtxn_div256 = pio_div256_from_float(
        pio_div_for_cycles(sys_hz, swclk_hz, SWD_RTXN_PIO_CYCLES));
    info->tx_hz = pio_effective_hz(sys_hz, SWD_TX_PIO_CYCLES_INT, info->tx_div256);
    info->rx_hz = pio_effective_hz(sys_hz, SWD_RX_PIO_CYCLES_INT, info->rx_div256);
    info->reqack_hz = pio_effective_hz(sys_hz, SWD_REQACK_PIO_CYCLES_INT,
        info->reqack_div256);
    info->wdata_hz = pio_effective_hz(sys_hz, SWD_WDATA_PIO_CYCLES_INT,
        info->wdata_div256);
    info->rtxn_hz = pio_effective_hz(sys_hz, SWD_RTXN_PIO_CYCLES_INT,
        info->rtxn_div256);
#endif
}

void swd_host_get_clock_info(swd_clock_info_t *info)
{
    if (!info) {
        return;
    }
    *info = s_clock_info;
}

const char *swd_host_backend_name(void)
{
#if SWD_USE_GPIO_REFERENCE
    return "gpio";
#else
    return "pio";
#endif
}

void swd_host_init(uint32_t swclk_hz)
{
    swd_debug_marker_init();
    gpio_set_function(SWDIO_PIN, GPIO_FUNC_SIO);
    gpio_set_function(SWCLK_PIN, GPIO_FUNC_SIO);
    gpio_set_input_enabled(SWDIO_PIN, true);
    gpio_set_input_enabled(SWCLK_PIN, true);
    gpio_pull_up(SWDIO_PIN);
    gpio_pull_up(SWCLK_PIN);
    gpio_set_slew_rate(SWDIO_PIN, GPIO_SLEW_RATE_FAST);
    gpio_set_slew_rate(SWCLK_PIN, GPIO_SLEW_RATE_FAST);
    gpio_set_drive_strength(SWDIO_PIN, GPIO_DRIVE_STRENGTH_12MA);
    gpio_set_drive_strength(SWCLK_PIN, GPIO_DRIVE_STRENGTH_12MA);
    swd_target_reset_init();

#if SWD_USE_GPIO_REFERENCE
    sio_hw->gpio_set = SWDIO_MASK | SWCLK_MASK;
    gpio_set_dir(SWDIO_PIN, GPIO_OUT);
    gpio_set_dir(SWCLK_PIN, GPIO_OUT);
    swd_host_set_clock(swclk_hz);
#else
    pio_gpio_init(s_pio, SWDIO_PIN);
    pio_gpio_init(s_pio, SWCLK_PIN);
    pio_gpio_init(s_wdata_pio, SWDIO_PIN);
    pio_gpio_init(s_wdata_pio, SWCLK_PIN);
    pio_gpio_init(s_rtxn_pio, SWDIO_PIN);
    pio_gpio_init(s_rtxn_pio, SWCLK_PIN);
    pio_bypass_swdio_input_sync(s_pio);
    pio_bypass_swdio_input_sync(s_wdata_pio);
    pio_bypass_swdio_input_sync(s_rtxn_pio);

    if (!s_configs_ready) {
        s_tx_offset = pio_add_program(s_pio, &swd_tx_program);
        s_rx_offset = pio_add_program(s_pio, &swd_rx_program);
        s_reqack_offset = pio_add_program(s_pio, &swd_req_ack_program);
        s_wdata_offset = pio_add_program(s_wdata_pio, &swd_write_txn_program);
        s_rtxn_offset = pio_add_program(s_rtxn_pio, &SWD_RTXN_PROGRAM);

        s_tx_config = swd_tx_program_get_default_config(s_tx_offset);
        sm_config_set_out_pins(&s_tx_config, SWDIO_PIN, 1);
        sm_config_set_set_pins(&s_tx_config, SWDIO_PIN, 1);
        sm_config_set_sideset_pins(&s_tx_config, SWCLK_PIN);
        sm_config_set_out_shift(&s_tx_config, true, false, 32);

        s_rx_config = swd_rx_program_get_default_config(s_rx_offset);
        sm_config_set_in_pins(&s_rx_config, SWDIO_PIN);
        sm_config_set_set_pins(&s_rx_config, SWDIO_PIN, 1);
        sm_config_set_sideset_pins(&s_rx_config, SWCLK_PIN);
        sm_config_set_in_shift(&s_rx_config, true, false, 32);

        s_rx_data_config = s_rx_config;
        sm_config_set_in_shift(&s_rx_data_config, true, true, 32);

        s_reqack_config = swd_req_ack_program_get_default_config(s_reqack_offset);
        sm_config_set_out_pins(&s_reqack_config, SWDIO_PIN, 1);
        sm_config_set_in_pins(&s_reqack_config, SWDIO_PIN);
        sm_config_set_set_pins(&s_reqack_config, SWDIO_PIN, 1);
        sm_config_set_sideset_pins(&s_reqack_config, SWCLK_PIN);
        sm_config_set_out_shift(&s_reqack_config, true, false, 32);
        sm_config_set_in_shift(&s_reqack_config, true, false, 32);

        s_wdata_config = swd_write_txn_program_get_default_config(s_wdata_offset);
        sm_config_set_out_pins(&s_wdata_config, SWDIO_PIN, 1);
        sm_config_set_in_pins(&s_wdata_config, SWDIO_PIN);
        sm_config_set_set_pins(&s_wdata_config, SWDIO_PIN, 1);
        sm_config_set_sideset_pins(&s_wdata_config, SWCLK_PIN);
        sm_config_set_jmp_pin(&s_wdata_config, SWDIO_PIN);
        sm_config_set_out_shift(&s_wdata_config, true, false, 32);

        pio_configure_rtxn_program();

        s_configs_ready = true;
    }

    swd_host_set_clock(swclk_hz);
    pio_prepare_swd_state_machines();
    swd_tx_bits(1u, 1u);
#endif
}

void swd_target_reset_init(void)
{
    gpio_set_function(NRST_PULL_PIN, GPIO_FUNC_SIO);
    gpio_set_input_enabled(NRST_PULL_PIN, true);
    gpio_disable_pulls(NRST_PULL_PIN);
    sio_hw->gpio_set = NRST_PULL_MASK;
    gpio_set_dir(NRST_PULL_PIN, GPIO_OUT);

    gpio_set_function(NRST_PIN, GPIO_FUNC_SIO);
    gpio_set_input_enabled(NRST_PIN, true);
    gpio_disable_pulls(NRST_PIN);
    sio_hw->gpio_set = NRST_MASK;
    gpio_set_dir(NRST_PIN, GPIO_OUT);
    s_reset_ready = true;
}

void swd_target_reset_assert(bool asserted)
{
    if (!s_reset_ready) {
        swd_target_reset_init();
    }

    sio_hw->gpio_set = NRST_PULL_MASK;
    gpio_set_dir(NRST_PULL_PIN, GPIO_OUT);

    if (asserted) {
        sio_hw->gpio_clr = NRST_MASK;
    } else {
        sio_hw->gpio_set = NRST_MASK;
    }
    gpio_set_dir(NRST_PIN, GPIO_OUT);
}

void swd_target_reset_release_hiz(void)
{
    if (!s_reset_ready) {
        swd_target_reset_init();
    }

    sio_hw->gpio_set = NRST_PULL_MASK;
    gpio_set_dir(NRST_PULL_PIN, GPIO_OUT);
    gpio_disable_pulls(NRST_PIN);
    gpio_set_dir(NRST_PIN, GPIO_IN);
}

uint8_t swd_turnaround_selftest(uint32_t swclk_hz, uint32_t repeat_count)
{
    uint8_t last_ack = 0xffu;

    if (repeat_count == 0u) {
        repeat_count = 1u;
    }

    swd_host_init(swclk_hz);

    gpio_set_function(SWDIO_TEST_PIN, GPIO_FUNC_SIO);
    gpio_set_input_enabled(SWDIO_TEST_PIN, true);
    gpio_disable_pulls(SWDIO_TEST_PIN);
    sio_hw->gpio_clr = SWDIO_TEST_MASK;
    gpio_set_dir(SWDIO_TEST_PIN, GPIO_OUT);

    for (uint32_t i = 0; i < repeat_count; i++) {
        last_ack = swd_request_ack(false, true, 0x00u);
        swd_tx_bits(0x5au, 8u);
        swd_tx_bits(0x00u, 8u);
        sleep_us(5);
    }

    gpio_set_dir(SWDIO_TEST_PIN, GPIO_IN);
    gpio_disable_pulls(SWDIO_TEST_PIN);
    pio_select_main_pio();

    return last_ack;
}

uint8_t swd_fake_ack_write_selftest(uint32_t swclk_hz,
                                    uint32_t repeat_count,
                                    uint32_t data,
                                    uint32_t *parity,
                                    uint32_t *fake_status)
{
    uint8_t last_ack = 0xffu;
    uint32_t last_status = 0u;
    uint32_t bit_parity = parity32(data);

    if (repeat_count == 0u) {
        repeat_count = 1u;
    }

    swd_host_init(swclk_hz);

    for (uint32_t i = 0; i < repeat_count; i++) {
        if (!fake_pio_arm_ack_ok()) {
            last_status = FAKE_ACK_STATUS_TIMEOUT_BASE | 0x0f00u;
            break;
        }
        last_ack = swd_write_request_data32(false, 0x00u, data);
        swd_idle();
        last_status = fake_pio_wait_status();
        sleep_us(5);
    }

    fake_pio_restore_rtxn_program();
    gpio_set_dir(SWDIO_TEST_PIN, GPIO_IN);
    gpio_disable_pulls(SWDIO_TEST_PIN);
    pio_select_main_pio();

    if (parity) {
        *parity = bit_parity;
    }
    if (fake_status) {
        *fake_status = last_status;
    }
    return last_ack;
}

void swd_line_reset(void)
{
    swd_tx_bits(0xffffffffu, 32u);
    swd_tx_bits(0xffffffffu, 32u);
}

void swd_jtag_to_swd(void)
{
    swd_line_reset();
    swd_tx_bits(0xe79eu, 16u);
    swd_line_reset();
    swd_tx_bits(0u, 8u);
}

static uint8_t swd_read_reg(bool ap, uint8_t addr, uint32_t *data)
{
    uint32_t value;
    uint32_t parity;
    uint8_t ack;

    ack = swd_read_request_data32(ap, addr, &value, &parity);
    s_debug.ack = ack;
    s_debug.data = 0;
    s_debug.parity = 0;
    s_debug.expected_parity = 0;

    if (ack == SWD_ACK_OK) {
        s_debug.data = value;
        s_debug.parity = parity;
        s_debug.expected_parity = parity32(value);
        if (parity != parity32(value)) {
            s_stats.parity_errors++;
            ack = 0u;
        } else if (data) {
            *data = value;
        }
        swd_idle();
        s_stats.ack_ok++;
    } else {
        if (ack == SWD_ACK_WAIT) {
            s_stats.ack_wait++;
        } else if (ack == SWD_ACK_FAULT) {
            s_stats.ack_fault++;
        } else {
            s_stats.ack_protocol++;
        }
        swd_turnaround_to_host();
        swd_idle();
    }

    return ack;
}

static uint8_t swd_write_reg(bool ap, uint8_t addr, uint32_t data)
{
    uint8_t ack;

    ack = swd_write_request_data32(ap, addr, data);
    s_debug.ack = ack;
    s_debug.data = data;
    s_debug.parity = 0;
    s_debug.expected_parity = parity32(data);

    if (ack == SWD_ACK_OK) {
        s_stats.ack_ok++;
    } else {
        if (ack == SWD_ACK_WAIT) {
            s_stats.ack_wait++;
        } else if (ack == SWD_ACK_FAULT) {
            s_stats.ack_fault++;
        } else {
            s_stats.ack_protocol++;
        }
        swd_turnaround_to_host();
        swd_idle();
    }

    return ack;
}

#if !SWD_USE_GPIO_REFERENCE
static swd_burst_result_t swd_read_pio_burst(uint32_t request, uint32_t *data, uint32_t count)
{
    swd_burst_result_t result = {
        .transferred = 0,
        .ack = SWD_ACK_OK,
    };
    uint32_t pins = SWCLK_MASK | ((request & 1u) ? SWDIO_MASK : 0u);
    int tx_dma;
    int rx_dma;
    bool timeout = false;
    bool pio_error = false;
    uint32_t rx_words = 0;
    if (count == 0u) {
        return result;
    }
    if (!data) {
        result.ack = 0u;
        s_stats.ack_protocol++;
        return result;
    }
    if (count > SWD_READ_BURST_DMA_MAX) {
        result.ack = 0u;
        s_stats.ack_protocol++;
        return result;
    }

    tx_dma = dma_claim_unused_channel(false);
    rx_dma = dma_claim_unused_channel(false);
    if (tx_dma < 0 || rx_dma < 0) {
        if (tx_dma >= 0) {
            dma_channel_unclaim((uint)tx_dma);
        }
        if (rx_dma >= 0) {
            dma_channel_unclaim((uint)rx_dma);
        }
        result.ack = 0u;
        s_stats.ack_protocol++;
        return result;
    }

    swd_debug_marker_set(true);
    pio_sm_set_enabled(s_rtxn_pio, s_rtxn_sm, false);
    pio_sm_init(s_rtxn_pio, s_rtxn_sm, s_rtxn_offset, &s_rtxn_config);
    pio_sm_clear_fifos(s_rtxn_pio, s_rtxn_sm);
    pio_sm_set_pindirs_with_mask(s_rtxn_pio, s_rtxn_sm, 0u, SWCLK_MASK | SWDIO_MASK);
    pio_interrupt_clear(s_rtxn_pio, 0);
    pio_interrupt_clear(s_rtxn_pio, 1);
    pio_clear_txstall(s_rtxn_pio, s_rtxn_sm);
    pio_sm_set_pins_with_mask(s_rtxn_pio, s_rtxn_sm, pins, SWCLK_MASK | SWDIO_MASK);
    pio_sm_set_pindirs_with_mask(s_rtxn_pio, s_rtxn_sm,
        SWCLK_MASK | SWDIO_MASK, SWCLK_MASK | SWDIO_MASK);
    pio_select_rtxn_pio();

    dma_channel_config rx_config = dma_channel_get_default_config((uint)rx_dma);
    channel_config_set_transfer_data_size(&rx_config, DMA_SIZE_32);
    channel_config_set_read_increment(&rx_config, false);
    channel_config_set_write_increment(&rx_config, true);
    channel_config_set_dreq(&rx_config, pio_get_dreq(s_rtxn_pio, s_rtxn_sm, false));
    dma_channel_configure((uint)rx_dma,
                          &rx_config,
                          s_read_burst_raw,
                          &s_rtxn_pio->rxf[s_rtxn_sm],
                          count * 2u,
                          false);

    dma_channel_config tx_config = dma_channel_get_default_config((uint)tx_dma);
    channel_config_set_transfer_data_size(&tx_config, DMA_SIZE_32);
    channel_config_set_read_increment(&tx_config, false);
    channel_config_set_write_increment(&tx_config, false);
    channel_config_set_dreq(&tx_config, pio_get_dreq(s_rtxn_pio, s_rtxn_sm, true));
    dma_channel_configure((uint)tx_dma,
                          &tx_config,
                          &s_rtxn_pio->txf[s_rtxn_sm],
                          &request,
                          count,
                          false);

    pio_sm_set_enabled(s_rtxn_pio, s_rtxn_sm, true);
    dma_start_channel_mask((1u << (uint)rx_dma) | (1u << (uint)tx_dma));

    absolute_time_t deadline = make_timeout_time_us(SWD_READ_BURST_TIMEOUT_US);
    while (dma_channel_is_busy((uint)rx_dma)) {
        if (pio_interrupt_get(s_rtxn_pio, 1)) {
            pio_error = true;
            break;
        }
        if (time_reached(deadline)) {
            timeout = true;
            break;
        }
        tight_loop_contents();
    }

    if (timeout || pio_error) {
        uint32_t remaining = dma_channel_hw_addr((uint)rx_dma)->transfer_count;
        rx_words = count * 2u;
        if (remaining <= rx_words) {
            rx_words -= remaining;
        } else {
            rx_words = 0;
        }
        dma_channel_abort((uint)tx_dma);
        dma_channel_abort((uint)rx_dma);
        result.ack = SWD_ACK_WAIT;
        s_debug.ack = result.ack;
        s_debug.data = 0;
        s_debug.parity = 0;
        s_debug.expected_parity = 0;
        s_stats.ack_wait++;
    } else {
        dma_channel_wait_for_finish_blocking((uint)tx_dma);
        pio_wait_txstall(s_rtxn_pio, s_rtxn_sm);
        rx_words = count * 2u;
    }

    pio_sm_set_enabled(s_rtxn_pio, s_rtxn_sm, false);
    pio_interrupt_clear(s_rtxn_pio, 1);
    dma_channel_unclaim((uint)tx_dma);
    dma_channel_unclaim((uint)rx_dma);

    {
        uint32_t complete = rx_words / 2u;
        if (complete > count) {
            complete = count;
        }
        for (uint32_t i = 0; i < complete; i++) {
            uint32_t value = s_read_burst_raw[i * 2u];
            uint32_t extra_raw = s_read_burst_raw[i * 2u + 1u] >> 31;
            uint32_t bit_parity = extra_raw & 1u;
            uint32_t expected_parity = parity32(value);

            s_debug.ack = SWD_ACK_OK;
            s_debug.data = value;
            s_debug.parity = bit_parity;
            s_debug.expected_parity = expected_parity;
            s_stats.ack_ok++;

            if (bit_parity != expected_parity) {
                s_stats.parity_errors++;
                result.ack = 0u;
                break;
            }

            data[i] = value;
            result.transferred++;
        }
    }

    pio_sm_clear_fifos(s_rtxn_pio, s_rtxn_sm);
    pio_sm_set_pindirs_with_mask(s_rtxn_pio, s_rtxn_sm, 0u, SWCLK_MASK | SWDIO_MASK);
    pio_select_main_pio();
    swd_debug_marker_set(false);

    if (timeout || pio_error) {
        swd_turnaround_to_host();
        swd_idle();
    }

    return result;
}
#endif

uint8_t swd_read_dp(uint8_t addr, uint32_t *data)
{
    return swd_read_reg(false, addr, data);
}

swd_burst_result_t swd_read_dp_reg_burst(uint8_t addr, uint32_t *data, uint32_t count)
{
    swd_burst_result_t result = {
        .transferred = 0,
        .ack = SWD_ACK_OK,
    };

    if (count == 0u) {
        return result;
    }
    if (!data) {
        result.ack = 0u;
        s_stats.ack_protocol++;
        return result;
    }

#if SWD_USE_GPIO_REFERENCE
    for (uint32_t i = 0; i < count; i++) {
        result.ack = swd_read_reg(false, addr, &data[i]);
        if (result.ack != SWD_ACK_OK) {
            return result;
        }
        result.transferred++;
    }
    return result;
#else
    return swd_read_pio_burst(make_request(false, true, addr), data, count);
#endif
}

uint8_t swd_write_dp(uint8_t addr, uint32_t data)
{
    return swd_write_reg(false, addr, data);
}

uint8_t swd_read_ap_reg(uint8_t addr, uint32_t *data)
{
    return swd_read_reg(true, addr, data);
}

swd_burst_result_t swd_read_ap_reg_burst(uint8_t addr, uint32_t *data, uint32_t count)
{
    swd_burst_result_t result = {
        .transferred = 0,
        .ack = SWD_ACK_OK,
    };

    if (count == 0u) {
        return result;
    }
    if (!data) {
        result.ack = 0u;
        s_stats.ack_protocol++;
        return result;
    }

#if SWD_USE_GPIO_REFERENCE
    for (uint32_t i = 0; i < count; i++) {
        result.ack = swd_read_reg(true, addr, &data[i]);
        if (result.ack != SWD_ACK_OK) {
            return result;
        }
        result.transferred++;
    }
    return result;
#else
    return swd_read_pio_burst(make_request(true, true, addr), data, count);
#endif
}

uint8_t swd_write_ap_reg(uint8_t addr, uint32_t data)
{
    return swd_write_reg(true, addr, data);
}

swd_burst_result_t swd_write_ap_reg_burst(uint8_t addr, const uint32_t *data, uint32_t count)
{
    swd_burst_result_t result = {
        .transferred = 0,
        .ack = SWD_ACK_OK,
    };

    if (count == 0u) {
        return result;
    }
    if (!data) {
        result.ack = 0u;
        s_stats.ack_protocol++;
        return result;
    }

#if SWD_USE_GPIO_REFERENCE
    for (uint32_t i = 0; i < count; i++) {
        result.ack = swd_write_reg(true, addr, data[i]);
        if (result.ack != SWD_ACK_OK) {
            return result;
        }
        result.transferred++;
    }
    return result;
#else
    return swd_write_pio_burst(make_request(true, false, addr), data, count);
#endif
}

uint8_t swd_read_idcode(uint32_t *idcode)
{
    return swd_read_dp(0x00u, idcode);
}

void swd_stats_reset(void)
{
    s_stats = (swd_stats_t){0};
}

swd_stats_t swd_stats_get(void)
{
    return s_stats;
}

swd_debug_t swd_debug_get(void)
{
    return s_debug;
}
