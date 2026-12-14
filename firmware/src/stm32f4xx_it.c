/*
 * stm32f4xx_it.c - interrupt handlers.
 * SVC / PendSV / SysTick are provided by the FreeRTOS port (FreeRTOSConfig.h).
 * HardFault_Handler is in main.c (prints and resets).
 */
#include "app.h"
#include "board.h"
#include "uart_io.h"

void NMI_Handler(void) { for (;;) { } }
void MemManage_Handler(void) { for (;;) { } }
void BusFault_Handler(void) { for (;;) { } }
void UsageFault_Handler(void) { for (;;) { } }
void DebugMon_Handler(void) { }

/* HAL timebase (1 kHz) - see hal_timebase_tim6.c */
void TIM6_DAC_IRQHandler(void)
{
    if (TIM6->SR & TIM_SR_UIF) {
        TIM6->SR = ~TIM_SR_UIF;
        HAL_IncTick();
    }
}

void USART1_IRQHandler(void) { uart_irq_handler(); }

/* Buttons */
void EXTI0_IRQHandler(void)   { HAL_GPIO_EXTI_IRQHandler(BTN_LEFT_PIN); }
void EXTI1_IRQHandler(void)   { HAL_GPIO_EXTI_IRQHandler(BTN_DOWN_PIN); }
void EXTI4_IRQHandler(void)   { HAL_GPIO_EXTI_IRQHandler(BTN_RIGHT_PIN); }
void EXTI9_5_IRQHandler(void) { HAL_GPIO_EXTI_IRQHandler(BTN_UP_PIN); }

void HAL_GPIO_EXTI_Callback(uint16_t pin)
{
    control_button_isr(pin);
}
