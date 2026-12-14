/*
 * hal_timebase_tim6.c - HAL 1 ms tick from TIM6 (PRD 5.5: FreeRTOS owns SysTick).
 * Overrides the weak HAL_InitTick / HAL_SuspendTick / HAL_ResumeTick.
 */
#include "stm32f4xx_hal.h"

HAL_StatusTypeDef HAL_InitTick(uint32_t TickPriority)
{
    RCC_ClkInitTypeDef clk;
    uint32_t latency;
    uint32_t timclk;

    __HAL_RCC_TIM6_CLK_ENABLE();
    HAL_RCC_GetClockConfig(&clk, &latency);
    timclk = HAL_RCC_GetPCLK1Freq();
    if (clk.APB1CLKDivider != RCC_HCLK_DIV1) {
        timclk *= 2u;   /* APB1 timers run at 2x PCLK1 when APB1 is divided */
    }

    TIM6->CR1 = 0;
    TIM6->PSC = (timclk / 1000000u) - 1u;   /* 1 MHz counter */
    TIM6->ARR = 1000u - 1u;                 /* 1 kHz update */
    TIM6->EGR = TIM_EGR_UG;
    TIM6->SR = 0;
    TIM6->DIER = TIM_DIER_UIE;
    TIM6->CR1 = TIM_CR1_CEN;

    if (TickPriority < (1UL << __NVIC_PRIO_BITS)) {
        HAL_NVIC_SetPriority(TIM6_DAC_IRQn, TickPriority, 0);
        uwTickPrio = TickPriority;
    }
    HAL_NVIC_EnableIRQ(TIM6_DAC_IRQn);
    return HAL_OK;
}

void HAL_SuspendTick(void) { TIM6->DIER &= ~TIM_DIER_UIE; }
void HAL_ResumeTick(void)  { TIM6->DIER |= TIM_DIER_UIE; }
