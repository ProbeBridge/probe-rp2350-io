#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "stm32l452_target.h"

#define STM32H750_AXI_SRAM_BASE 0x24001000u

bool stm32h750_reset_halt_core(stm32l452_init_t *result);
bool stm32h750_init_hsi_pll_192mhz(stm32l452_init_t *result);
