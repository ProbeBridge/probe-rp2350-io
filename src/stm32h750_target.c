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
#define SYSCFG_PWRCR 0x5800042cu
#define PWR_CR3 0x5802480cu
#define PWR_D3CR 0x58024818u
#define RCC_CR 0x58024400u
#define RCC_CFGR 0x58024410u
#define RCC_D1CFGR 0x58024418u
#define RCC_D2CFGR 0x5802441cu
#define RCC_D3CFGR 0x58024420u
#define RCC_PLLCKSELR 0x58024428u
#define RCC_PLLCFGR 0x5802442cu
#define RCC_PLL1DIVR 0x58024430u
#define RCC_PLL1FRACR 0x58024434u
#define RCC_APB4ENR 0x580244f4u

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

#define RCC_D1CFGR_HPRE_DIV2 0x00000008u
#define RCC_D1CFGR_D1PPRE_DIV2 0x00000040u
#define RCC_D2CFGR_D2PPRE1_DIV2 0x00000040u
#define RCC_D2CFGR_D2PPRE2_DIV2 0x00000400u
#define RCC_D3CFGR_D3PPRE_DIV2 0x00000040u

#define RCC_PLLCKSELR_PLLSRC_HSI 0x00000000u
#define RCC_PLLCKSELR_DIVM1_SHIFT 4u

#define RCC_PLLCFGR_PLL1FRACEN 0x00000001u
#define RCC_PLLCFGR_PLL1VCOSEL 0x00000002u
#define RCC_PLLCFGR_PLL1RGE_MASK 0x0000000cu
#define RCC_PLLCFGR_PLL1RGE_3 0x0000000cu
#define RCC_PLLCFGR_DIVP1EN 0x00010000u
#define RCC_PLLCFGR_DIVQ1EN 0x00020000u
#define RCC_PLLCFGR_DIVR1EN 0x00040000u

#define RCC_APB4ENR_SYSCFGEN 0x00000002u

#define PWR_CR3_SCUEN 0x00000004u
#define PWR_CR3_LDOEN 0x00000002u
#define PWR_CR3_BYPASS 0x00000001u
#define PWR_CR3_SUPPLY_MASK (PWR_CR3_SCUEN | PWR_CR3_LDOEN | PWR_CR3_BYPASS)
#define PWR_D3CR_VOS_MASK 0x0000c000u
#define PWR_D3CR_VOS_SCALE1 0x0000c000u
#define PWR_D3CR_VOSRDY 0x00002000u
#define SYSCFG_PWRCR_ODEN 0x00000001u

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

static bool mem_mmw_retry(uint32_t addr,
                          uint32_t set_bits,
                          uint32_t clear_bits,
                          uint32_t *last,
                          uint32_t attempts)
{
    for (uint32_t i = 0; i < attempts; i++) {
        if (mem_mmw(addr, set_bits, clear_bits, last)) {
            return true;
        }
        (void)swd_memap_recover();
        sleep_us(10);
    }
    return false;
}

static bool mem_write32_retry(uint32_t addr, uint32_t value, uint32_t attempts)
{
    for (uint32_t i = 0; i < attempts; i++) {
        if (swd_mem_write32(addr, value)) {
            return true;
        }
        (void)swd_memap_recover();
        sleep_us(10);
    }
    return false;
}

static bool mem_modify32(uint32_t addr, uint32_t clear_mask, uint32_t set_bits, uint32_t *last)
{
    uint32_t value = 0;

    if (!swd_mem_read32(addr, &value)) {
        return false;
    }
    value = (value & ~clear_mask) | set_bits;
    if (!swd_mem_write32(addr, value)) {
        return false;
    }
    if (last) {
        *last = value;
    }
    return true;
}

static bool h750_enable_syscfg_clock(void)
{
    uint32_t value = 0;

    for (uint32_t attempt = 0; attempt < 4; attempt++) {
        if (mem_mmw(RCC_APB4ENR, RCC_APB4ENR_SYSCFGEN, 0, &value)) {
            for (uint32_t i = 0; i < 16; i++) {
                if (!swd_mem_read32(RCC_APB4ENR, &value)) {
                    break;
                }
                if (value & RCC_APB4ENR_SYSCFGEN) {
                    sleep_us(10);
                    return true;
                }
                sleep_us(10);
            }
        }
        (void)swd_memap_recover();
    }
    return false;
}

static uint32_t pll1divr_value(uint32_t n, uint32_t p, uint32_t q, uint32_t r)
{
    return ((n - 1u) & 0x000001ffu) |
           (((p - 1u) << 9u) & 0x0000fe00u) |
           (((q - 1u) << 16u) & 0x007f0000u) |
           (((r - 1u) << 24u) & 0x7f000000u);
}

static bool h750_configure_scale0(stm32l452_init_t *result)
{
    uint32_t pwr_cr3 = 0;
    uint32_t pwr_d3cr = 0;
    uint32_t syscfg_pwrcr = 0;
    bool ok = true;

    ok = ok && swd_mem_read32(PWR_CR3, &pwr_cr3);
    if (ok && (pwr_cr3 & PWR_CR3_SCUEN)) {
        ok = ok && mem_modify32(PWR_CR3, PWR_CR3_SUPPLY_MASK, PWR_CR3_LDOEN, &pwr_cr3);
        sleep_us(100);
    } else if (ok && ((pwr_cr3 & PWR_CR3_SUPPLY_MASK) != PWR_CR3_LDOEN)) {
        ok = false;
    }

    ok = ok && h750_enable_syscfg_clock();
    ok = ok && mem_modify32(PWR_D3CR, PWR_D3CR_VOS_MASK, PWR_D3CR_VOS_SCALE1, &pwr_d3cr);
    ok = ok && poll_bits(PWR_D3CR, PWR_D3CR_VOSRDY, PWR_D3CR_VOSRDY, &pwr_d3cr);
    ok = ok && mem_mmw_retry(SYSCFG_PWRCR, SYSCFG_PWRCR_ODEN, 0, &syscfg_pwrcr, 8);
    ok = ok && poll_bits(PWR_D3CR, PWR_D3CR_VOSRDY, PWR_D3CR_VOSRDY, &pwr_d3cr);

    if (!ok) {
        (void)swd_mem_read32(PWR_CR3, &pwr_cr3);
        (void)swd_mem_read32(PWR_D3CR, &pwr_d3cr);
        (void)swd_mem_read32(SYSCFG_PWRCR, &syscfg_pwrcr);
    }

    if (result) {
        result->pwr_cr3 = pwr_cr3;
        result->pwr_d3cr = pwr_d3cr;
        result->syscfg_pwrcr = syscfg_pwrcr;
    }
    return ok;
}

static bool h750_configure_scale0_retry(stm32l452_init_t *result)
{
    for (uint32_t i = 0; i < 4; i++) {
        if (h750_configure_scale0(result)) {
            return true;
        }
        (void)swd_memap_recover();
        sleep_ms(1);
    }
    return false;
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
        (void)swd_memap_recover();
        if (!swd_mem_read32(ARM_CPUID, &cpuid) || cpuid == 0u) {
            halted = false;
        } else {
            fill_debug_freeze_regs(result);
        }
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

bool stm32h750_init_pll_480mhz(stm32l452_init_t *result)
{
    uint32_t cr = 0;
    uint32_t cfgr = 0;
    uint32_t acr = 0;
    uint32_t d1cfgr = 0;
    uint32_t pllckselr = 0;
    uint32_t pllcfgr = 0;
    uint32_t pll1divr = 0;
    bool ok = true;

    ok = ok && mem_mmw(FLASH_ACR, 0x00000004u, 0x0000000bu, &acr);
    ok = ok && poll_bits(FLASH_ACR, 0x0000000fu, 0x00000004u, &acr);
    ok = ok && h750_configure_scale0_retry(result);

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
    ok = ok && swd_mem_write32(RCC_D1CFGR, RCC_D1CFGR_HPRE_DIV2 | RCC_D1CFGR_D1PPRE_DIV2);
    ok = ok && swd_mem_write32(RCC_D2CFGR, RCC_D2CFGR_D2PPRE1_DIV2 | RCC_D2CFGR_D2PPRE2_DIV2);
    ok = ok && swd_mem_write32(RCC_D3CFGR, RCC_D3CFGR_D3PPRE_DIV2);

    pllckselr = RCC_PLLCKSELR_PLLSRC_HSI | (4u << RCC_PLLCKSELR_DIVM1_SHIFT);
    pllcfgr = RCC_PLLCFGR_DIVP1EN | RCC_PLLCFGR_DIVQ1EN |
              RCC_PLLCFGR_DIVR1EN | RCC_PLLCFGR_PLL1RGE_3;
    pll1divr = pll1divr_value(60u, 2u, 4u, 2u);

    ok = ok && swd_mem_write32(RCC_PLLCKSELR, pllckselr);
    ok = ok && swd_mem_write32(RCC_PLL1DIVR, pll1divr);
    ok = ok && swd_mem_write32(RCC_PLL1FRACR, 0);
    ok = ok && mem_modify32(RCC_PLLCFGR,
                            RCC_PLLCFGR_PLL1FRACEN |
                                RCC_PLLCFGR_PLL1VCOSEL |
                                RCC_PLLCFGR_PLL1RGE_MASK,
                            pllcfgr,
                            &pllcfgr);
    ok = ok && swd_mem_read32(RCC_CR, &cr);
    ok = ok && mem_write32_retry(RCC_CR, cr | RCC_CR_PLL1ON, 4);
    ok = ok && poll_bits(RCC_CR, RCC_CR_PLL1RDY, RCC_CR_PLL1RDY, &cr);
    ok = ok && mem_modify32(RCC_CFGR, RCC_CFGR_SW_MASK, RCC_CFGR_SW_PLL1, &cfgr);
    ok = ok && poll_bits(RCC_CFGR, RCC_CFGR_SWS_MASK, RCC_CFGR_SWS_PLL1, &cfgr);
    ok = ok && swd_mem_read32(RCC_D1CFGR, &d1cfgr);
    ok = ok && swd_mem_read32(RCC_PLLCKSELR, &pllckselr);
    ok = ok && swd_mem_read32(RCC_PLLCFGR, &pllcfgr);
    ok = ok && swd_mem_read32(RCC_PLL1DIVR, &pll1divr);
    ok = ok && swd_mem_read32(FLASH_ACR, &acr);

    if (result) {
        result->clock_ok = ok;
        result->rcc_cr = cr;
        result->rcc_cfgr = cfgr;
        result->rcc_d1cfgr = d1cfgr;
        result->rcc_pllckselr = pllckselr;
        result->rcc_pllcfgr = pllcfgr;
        result->rcc_pll1divr = pll1divr;
        result->flash_acr = acr;
    }
    return ok;
}
