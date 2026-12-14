/*
 * board.c - GPIO for LEDs, buzzer and buttons; DWT microsecond delay; RNG.
 */
#include "board.h"

void board_gpio_init(void)
{
    GPIO_InitTypeDef g = {0};

    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_GPIOE_CLK_ENABLE();
    __HAL_RCC_GPIOF_CLK_ENABLE();

    /* Defined default state BEFORE the pins become outputs (PRD 5.6):
     * LEDs off (high, active-low), buzzer off (low, active-high). */
    HAL_GPIO_WritePin(LED_RED_PORT, LED_RED_PIN, GPIO_PIN_SET);
    HAL_GPIO_WritePin(LED_BLUE_PORT, LED_BLUE_PIN, GPIO_PIN_SET);
    HAL_GPIO_WritePin(BUZZER_PORT, BUZZER_PIN, GPIO_PIN_RESET);

    g.Mode = GPIO_MODE_OUTPUT_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    g.Pin = LED_RED_PIN | LED_BLUE_PIN;
    HAL_GPIO_Init(GPIOF, &g);
    g.Pin = BUZZER_PIN;
    HAL_GPIO_Init(BUZZER_PORT, &g);

    /* Buttons: falling edge = press */
    g.Mode = GPIO_MODE_IT_FALLING;
    g.Pull = GPIO_PULLUP;
    g.Pin = BTN_LEFT_PIN | BTN_DOWN_PIN | BTN_RIGHT_PIN | BTN_UP_PIN;
    HAL_GPIO_Init(BTN_PORT, &g);

    HAL_NVIC_SetPriority(EXTI0_IRQn, IRQ_PRIO_EXTI, 0);
    HAL_NVIC_SetPriority(EXTI1_IRQn, IRQ_PRIO_EXTI, 0);
    HAL_NVIC_SetPriority(EXTI4_IRQn, IRQ_PRIO_EXTI, 0);
    HAL_NVIC_SetPriority(EXTI9_5_IRQn, IRQ_PRIO_EXTI, 0);
    HAL_NVIC_EnableIRQ(EXTI0_IRQn);
    HAL_NVIC_EnableIRQ(EXTI1_IRQn);
    HAL_NVIC_EnableIRQ(EXTI4_IRQn);
    HAL_NVIC_EnableIRQ(EXTI9_5_IRQn);

    /* DWT cycle counter for board_delay_us() (soft I2C timing) */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

void board_led_red(bool on)  { HAL_GPIO_WritePin(LED_RED_PORT, LED_RED_PIN, on ? GPIO_PIN_RESET : GPIO_PIN_SET); }
void board_led_blue(bool on) { HAL_GPIO_WritePin(LED_BLUE_PORT, LED_BLUE_PIN, on ? GPIO_PIN_RESET : GPIO_PIN_SET); }
void board_buzzer(bool on)   { HAL_GPIO_WritePin(BUZZER_PORT, BUZZER_PIN, on ? GPIO_PIN_SET : GPIO_PIN_RESET); }

/* Actual state is read from the output data register, not from a variable. */
bool board_led_red_is_on(void)  { return (LED_RED_PORT->ODR & LED_RED_PIN) == 0u; }
bool board_led_blue_is_on(void) { return (LED_BLUE_PORT->ODR & LED_BLUE_PIN) == 0u; }
bool board_buzzer_is_on(void)   { return (BUZZER_PORT->ODR & BUZZER_PIN) != 0u; }

bool board_button_pressed(uint16_t pin)
{
    return HAL_GPIO_ReadPin(BTN_PORT, pin) == GPIO_PIN_RESET;
}

void board_delay_us(uint32_t us)
{
    uint32_t start = DWT->CYCCNT;
    uint32_t ticks = us * (SystemCoreClock / 1000000u);
    while ((DWT->CYCCNT - start) < ticks) {
    }
}

uint32_t board_random32(void)
{
    __HAL_RCC_RNG_CLK_ENABLE();
    RNG->CR |= RNG_CR_RNGEN;
    for (uint32_t i = 0; i < 100000u; i++) {
        if (RNG->SR & (RNG_SR_CECS | RNG_SR_SECS)) {
            break;
        }
        if (RNG->SR & RNG_SR_DRDY) {
            uint32_t v = RNG->DR;
            RNG->CR &= ~RNG_CR_RNGEN;
            return v;
        }
    }
    /* RNG unavailable (e.g. no 48 MHz clock): fall back to a weak mix */
    return DWT->CYCCNT ^ 0xA5A5F00Du ^ (uint32_t)HAL_GetTick();
}
