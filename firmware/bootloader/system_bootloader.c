#include "ch32v30x.h"

uint32_t SystemCoreClock = 96000000u;
uint8_t g_clock_from_hse = 0u;

void SystemInit(void)
{
    /* Reset RCC to clean HSI state */
    RCC->CTLR |= (uint32_t)0x00000001u;
    RCC->CFGR0 &= (uint32_t)0xF0FF0000u;
    RCC->CTLR &= (uint32_t)0xFEF6FFFFu;
    RCC->CTLR &= (uint32_t)0xFFFBFFFFu;
    RCC->CFGR0 &= (uint32_t)0xFF00FFFFu;
    RCC->CTLR &= (uint32_t)0xEBFFFFFFu;
    RCC->INTR = 0x00FF0000u;
    RCC->CFGR2 = 0x00000000u;

    /* Try 8 MHz HSE first (Y1 on AmpCat v1.0) */
    __IO uint32_t timeout = 0;
    RCC->CTLR |= RCC_HSEON;
    while (((RCC->CTLR & RCC_HSERDY) == 0u) && (timeout < 0x8000u)) {
        timeout++;
    }

    /* HCLK = SYSCLK = 96 MHz, PCLK2 = 96 MHz, PCLK1 = 48 MHz */
    RCC->CFGR0 |= (uint32_t)RCC_HPRE_DIV1;
    RCC->CFGR0 |= (uint32_t)RCC_PPRE2_DIV1;
    RCC->CFGR0 |= (uint32_t)RCC_PPRE1_DIV2;
    RCC->CFGR0 &= (uint32_t)~(RCC_PLLSRC | RCC_PLLXTPRE | RCC_PLLMULL);

    if (RCC->CTLR & RCC_HSERDY) {
        g_clock_from_hse = 1u;
        /* PLLCLK = 8 MHz HSE * 12 = 96 MHz (CH32V30x_D8C uses EXTEN encodings) */
        RCC->CFGR0 |= (uint32_t)(RCC_PLLSRC_HSE | RCC_PLLXTPRE_HSE | RCC_PLLMULL12_EXTEN);
    } else {
        /* Fallback to 8 MHz HSI (un-divided via EXTEN) * 12 = 96 MHz */
        g_clock_from_hse = 0u;
        EXTEN->EXTEN_CTR |= EXTEN_PLL_HSI_PRE;
        RCC->CFGR0 |= (uint32_t)(RCC_PLLSRC_HSI_Div2 | RCC_PLLMULL12_EXTEN);
    }

    RCC->CTLR |= RCC_PLLON;
    while ((RCC->CTLR & RCC_PLLRDY) == 0u) {
    }

    RCC->CFGR0 &= (uint32_t)~RCC_SW;
    RCC->CFGR0 |= (uint32_t)RCC_SW_PLL;
    while ((RCC->CFGR0 & RCC_SWS) != 0x08u) {
    }

    SystemCoreClock = 96000000u;
}
