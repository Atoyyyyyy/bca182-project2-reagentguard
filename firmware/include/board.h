/*
 * board.h - RT-Spark (HW1.1) pin map used by this firmware.
 * Source: RT-Spark schematic HW1.1 (docs/RT-Spark_schematic_HW1.1.pdf, sheets 5/6)
 * cross-checked with the RT-Thread BSP. See docs/PRD.md section 3.
 */
#ifndef BOARD_H
#define BOARD_H

#include "stm32f4xx_hal.h"
#include <stdbool.h>

/* User LEDs D4 (red/blue pair, common anode): ACTIVE-LOW */
#define LED_RED_PORT    GPIOF
#define LED_RED_PIN     GPIO_PIN_12
#define LED_BLUE_PORT   GPIOF
#define LED_BLUE_PIN    GPIO_PIN_11

/* Active buzzer BUZ1 via SS8050: ACTIVE-HIGH */
#define BUZZER_PORT     GPIOB
#define BUZZER_PIN      GPIO_PIN_0

/* Buttons: active-low, internal pull-up, EXTI falling edge */
#define BTN_PORT        GPIOC
#define BTN_LEFT_PIN    GPIO_PIN_0   /* EXTI0 */
#define BTN_DOWN_PIN    GPIO_PIN_1   /* EXTI1 */
#define BTN_RIGHT_PIN   GPIO_PIN_4   /* EXTI4 */
#define BTN_UP_PIN      GPIO_PIN_5   /* EXTI9_5 */

/* Hardware I2C2 (AP3216C 0x1E, ICM-20608-G 0x68, audio codec): AF4 */
#define I2C2_PORT       GPIOF
#define I2C2_SDA_PIN    GPIO_PIN_0
#define I2C2_SCL_PIN    GPIO_PIN_1

/* Software I2C for the AHT21 (0x38): PE0 = SCL, PE1 = SDA */
#define SWI2C_PORT      GPIOE
#define SWI2C_SCL_PIN   GPIO_PIN_0
#define SWI2C_SDA_PIN   GPIO_PIN_1

/* Debug UART = ST-LINK/V2-1 virtual COM port: USART1 PA9 TX / PA10 RX, AF7 */

/* NVIC priorities (must be >= 5 numerically when the ISR uses FreeRTOS) */
#define IRQ_PRIO_UART   6
#define IRQ_PRIO_EXTI   6

void board_gpio_init(void);          /* outputs to their safe OFF state first */
void board_led_red(bool on);
void board_led_blue(bool on);
void board_buzzer(bool on);
bool board_led_red_is_on(void);      /* read back from ODR */
bool board_led_blue_is_on(void);
bool board_buzzer_is_on(void);
bool board_button_pressed(uint16_t pin);
void board_delay_us(uint32_t us);    /* DWT cycle counter, short waits only */
uint32_t board_random32(void);       /* hardware RNG */

#endif /* BOARD_H */
