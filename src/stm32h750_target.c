#include "stm32h750_target.h"

#include "pico/stdlib.h"
#include "swd_host.h"
#include "swd_memap.h"

#define ARM_CPUID 0xe000ed00u
#define ARM_DFSR 0xe000ed30u
#define ARM_DEMCR 0xe000edFCu
#define ARM_DHCSR 0xe000edf0u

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
#define DFSR_CLEAR_ALL 0x0000001fu

#define DBGMCU_IDCODE 0x5c001000u
#define DBGMCU_CR 0x5c001004u
#define DBGMCU_APB3FZ1 0x5c001034u
#define DBGMCU_APB1LFZ1 0x5c00103cu
#define DBGMCU_APB4FZ1 0x5c001054u

#define DBGMCU_CR_DEBUG_CLOCKS 0x00700000u
#define DBGMCU_CR_D1_D2_LOW_POWER 0x0000003fu
#define DBGMCU_APB3FZ1_WWDG1 0x00000040u
#define DBGMCU_APB1LFZ1_WWDG2 0x00000800u
#define DBGMCU_APB4FZ1_IWDG1_IWDG2 0x000c0000u

#define FLASH_ACR 0x52002000u
#define RCC_CR 0x58024400u
#define RCC_CFGR 0x58024410u
#define RCC_D1CFGR 0x58024418u
#define RCC_D2CFGR 0x5802441cu
#define RCC_D3CFGR 0x58024420u
#define RCC_PLLCKSELR 0x58024428u
#define RCC_PLLCFGR 0x5802442cu
#define RCC_PLL1DIVR 0x58024430u

#define RCC_CR_HSION 0x00000001u
#define RCC_CR_HSIRDY 0x00000004u
#define RCC_CR_HSIDIV_MASK 0x00000018u
#define RCC_CR_PLL1ON 0x01000000u
#define RCC_CR_PLL1RDY 0x02000000u
#define RCC_CFGR_SW_MASK 0x00000007u
#define RCC_CFGR_SW_HSI 0x00000000u
#define RCC_CFGR_SW_PLL1 0x00000003u
#define RCC_CFGR_SWS_MASK 0x00000038u
#define RCC_CFGR_SWS_HSI 0x00000000u
#define RCC_CFGR_SWS_PLL1 0x00000018u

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

static bool mem_mmw(uint32_t addr, uint32_t set_bits, uint32_t clear_bits, uint32_t *last)
{
    uint32_t value = 0;

    if (!swd_mem_read32(addr, &value)) {
        return false;
    }
    value = (value | set_bits) & ~clear_bits;
    if (!swd_mem_write32(addr, value)) {
        return false;
    }
    if (last) {
        *last = value;
    }
    return true;
}

static void fill_debug_freeze_regs(stm32l452_init_t *result)
{
    uint32_t dbgmcu_id = 0;
    uint32_t dbgmcu_cr = 0;
    uint32_t apb1_fz = 0;

    (void)swd_mem_read32(DBGMCU_IDCODE, &dbgmcu_id);
    (void)mem_mmw(DBGMCU_CR,
                  DBGMCU_CR_DEBUG_CLOCKS | DBGMCU_CR_D1_D2_LOW_POWER,
                  0,
                  &dbgmcu_cr);
    (void)mem_mmw(DBGMCU_APB3FZ1, DBGMCU_APB3FZ1_WWDG1, 0, NULL);
    (void)mem_mmw(DBGMCU_APB1LFZ1, DBGMCU_APB1LFZ1_WWDG2, 0, &apb1_fz);
    (void)mem_mmw(DBGMCU_APB4FZ1, DBGMCU_APB4FZ1_IWDG1_IWDG2, 0, NULL);

    if (result) {
        result->dbgmcu_idcode = dbgmcu_id;
        result->dbgmcu_cr = dbgmcu_cr;
        result->dbgmcu_apb1_fz = apb1_fz;
    }
}

bool stm32h750_reset_halt_core(stm32l452_init_t *result)
{
    const uint32_t demcr_request = DEMCR_TRCENA |
                                   DEMCR_VC_HARDERR |
                                   DEMCR_VC_BUSERR |
                                   DEMCR_VC_CORERESET;
    uint32_t cpuid = 0;
    uint32_t dhcsr_before = 0;
    uint32_t dhcsr = 0;
    uint32_t demcr = 0;
    uint32_t demcr_after_reset = 0;
    uint32_t dfsr = 0;
    bool halted = false;

    if (result) {
        *result = (stm32l452_init_t){0};
    }

    swd_target_reset_assert(false);
    sleep_ms(2);
    (void)swd_memap_init(NULL);
    (void)swd_mem_read32(ARM_CPUID, &cpuid);
    (void)swd_mem_read32(ARM_DHCSR, &dhcsr_before);
    (void)swd_mem_write32(ARM_DFSR, DFSR_CLEAR_ALL);
    (void)swd_mem_write32(ARM_DEMCR, demcr_request);
    (void)swd_mem_write32(ARM_DHCSR, DHCSR_DBGKEY | DHCSR_C_DEBUGEN | DHCSR_C_HALT);
    (void)swd_mem_read32(ARM_DEMCR, &demcr);

    swd_target_reset_assert(true);
    sleep_ms(5);
    swd_target_reset_assert(false);
    sleep_us(200);

    for (uint32_t i = 0; i < 500; i++) {
        if ((i & 0x0fu) == 0u) {
            (void)swd_memap_init(NULL);
        }
        if (swd_mem_read32(ARM_DHCSR, &dhcsr)) {
            if ((dhcsr & DHCSR_S_HALT) == DHCSR_S_HALT) {
                halted = true;
                break;
            }
            uint32_t dhcsr_ctrl = (dhcsr | DHCSR_C_DEBUGEN | DHCSR_C_HALT) &
                                  ~(DHCSR_C_STEP | DHCSR_C_MASKINTS);
            (void)swd_mem_write32(ARM_DHCSR, DHCSR_DBGKEY | (dhcsr_ctrl & 0x0000ffffu));
        }
        sleep_ms(1);
    }

    (void)swd_mem_read32(ARM_CPUID, &cpuid);
    (void)swd_mem_read32(ARM_DEMCR, &demcr_after_reset);
    (void)swd_mem_read32(ARM_DFSR, &dfsr);
    if (halted) {
        fill_debug_freeze_regs(result);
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
        result->dfsr = dfsr;
        result->reset_method = 4;
    }

    return halted;
}

bool stm32h750_init_hsi_pll_192mhz(stm32l452_init_t *result)
{
    uint32_t cr = 0;
    uint32_t cfgr = 0;
    uint32_t acr = 0;
    bool ok = true;

    ok = ok && mem_mmw(FLASH_ACR, 0x00000004u, 0x0000000bu, &acr);
    ok = ok && poll_bits(FLASH_ACR, 0x0000000fu, 0x00000004u, &acr);

    ok = ok && mem_mmw(RCC_CR, RCC_CR_HSION, RCC_CR_HSIDIV_MASK, &cr);
    ok = ok && poll_bits(RCC_CR, RCC_CR_HSIRDY, RCC_CR_HSIRDY, &cr);

    ok = ok && mem_mmw(RCC_CFGR, RCC_CFGR_SW_HSI, RCC_CFGR_SW_MASK, &cfgr);
    ok = ok && poll_bits(RCC_CFGR, RCC_CFGR_SWS_MASK, RCC_CFGR_SWS_HSI, &cfgr);

    ok = ok && swd_mem_read32(RCC_CR, &cr);
    if (ok && (cr & RCC_CR_PLL1ON)) {
        ok = ok && swd_mem_write32(RCC_CR, cr & ~RCC_CR_PLL1ON);
        ok = ok && poll_bits(RCC_CR, RCC_CR_PLL1RDY, 0, &cr);
    }

    ok = ok && mem_mmw(RCC_CFGR, 0x10000000u, 0xee000007u, &cfgr);
    ok = ok && swd_mem_write32(RCC_D1CFGR, 0x00000040u);
    ok = ok && swd_mem_write32(RCC_D2CFGR, 0x00000440u);
    ok = ok && swd_mem_write32(RCC_D3CFGR, 0x00000040u);
    ok = ok && swd_mem_write32(RCC_PLLCKSELR, 0x00000040u);
    ok = ok && mem_mmw(RCC_PLLCFGR, 0x0001000cu, 0x00000002u, NULL);
    ok = ok && swd_mem_write32(RCC_PLL1DIVR, 0x01070217u);
    ok = ok && mem_mmw(RCC_CR, RCC_CR_PLL1ON, 0, &cr);
    ok = ok && poll_bits(RCC_CR, RCC_CR_PLL1RDY, RCC_CR_PLL1RDY, &cr);
    ok = ok && mem_mmw(RCC_CFGR, RCC_CFGR_SW_PLL1, 0, &cfgr);
    ok = ok && poll_bits(RCC_CFGR, RCC_CFGR_SWS_MASK, RCC_CFGR_SWS_PLL1, &cfgr);
    ok = ok && swd_mem_read32(FLASH_ACR, &acr);

    if (result) {
        result->clock_ok = ok;
        result->rcc_cr = cr;
        result->rcc_cfgr = cfgr;
        result->flash_acr = acr;
    }
    return ok;
}
