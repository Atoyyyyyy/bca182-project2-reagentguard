/*
 * uart_io.c - USART1 driver (register-level IRQ, HAL init) + diagnostic log.
 */
#include "uart_io.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "board.h"
#include "semphr.h"
#include "stream_buffer.h"
#include "task.h"

static UART_HandleTypeDef huart1;
static StreamBufferHandle_t sbTx;
static StreamBufferHandle_t sbRx;
static SemaphoreHandle_t mtxTx;          /* PRD "mtxLog": keeps lines whole */
static volatile uint32_t rxOverruns;

#define TX_BUF_SIZE 4096
#define RX_BUF_SIZE 2048

void uart_io_init(void)
{
    GPIO_InitTypeDef g = {0};

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_USART1_CLK_ENABLE();

    g.Pin = GPIO_PIN_9 | GPIO_PIN_10;
    g.Mode = GPIO_MODE_AF_PP;
    g.Pull = GPIO_PULLUP;
    g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
    g.Alternate = GPIO_AF7_USART1;
    HAL_GPIO_Init(GPIOA, &g);

    huart1.Instance = USART1;
    huart1.Init.BaudRate = 115200;
    huart1.Init.WordLength = UART_WORDLENGTH_8B;
    huart1.Init.StopBits = UART_STOPBITS_1;
    huart1.Init.Parity = UART_PARITY_NONE;
    huart1.Init.Mode = UART_MODE_TX_RX;
    huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    huart1.Init.OverSampling = UART_OVERSAMPLING_16;
    HAL_UART_Init(&huart1);

    sbTx = xStreamBufferCreate(TX_BUF_SIZE, 1);
    sbRx = xStreamBufferCreate(RX_BUF_SIZE, 1);
    mtxTx = xSemaphoreCreateMutex();
    configASSERT(sbTx && sbRx && mtxTx);

    /* RX interrupt on; TX interrupt is enabled only while data is queued. */
    USART1->CR1 |= USART_CR1_RXNEIE;
    HAL_NVIC_SetPriority(USART1_IRQn, IRQ_PRIO_UART, 0);
    HAL_NVIC_EnableIRQ(USART1_IRQn);
}

static void polled_write(const char *d, size_t n)
{
    HAL_UART_Transmit(&huart1, (uint8_t *)d, (uint16_t)n, 1000);
}

void uart_write(const char *data, size_t len)
{
    if (xTaskGetSchedulerState() != taskSCHEDULER_RUNNING) {
        polled_write(data, len);   /* boot messages, before tasks run */
        return;
    }
    xSemaphoreTake(mtxTx, portMAX_DELAY);
    while (len > 0) {
        size_t k = xStreamBufferSend(sbTx, data, len, 0);
        USART1->CR1 |= USART_CR1_TXEIE;
        if (k == 0) {
            vTaskDelay(1);   /* buffer full: let the ISR drain it (no busy wait) */
        }
        data += k;
        len -= k;
    }
    xSemaphoreGive(mtxTx);
}

void uart_irq_handler(void)
{
    BaseType_t woken = pdFALSE;
    uint32_t sr = USART1->SR;

    if (sr & (USART_SR_RXNE | USART_SR_ORE | USART_SR_FE | USART_SR_NE)) {
        uint8_t b = (uint8_t)USART1->DR;   /* reading SR then DR clears ORE/FE/NE */
        if (sr & USART_SR_ORE) {
            rxOverruns++;
        }
        if (sr & USART_SR_RXNE) {
            if (xStreamBufferSendFromISR(sbRx, &b, 1, &woken) != 1) {
                rxOverruns++;
            }
        }
    }
    if ((USART1->CR1 & USART_CR1_TXEIE) && (sr & USART_SR_TXE)) {
        uint8_t c;
        if (xStreamBufferReceiveFromISR(sbTx, &c, 1, &woken) == 1) {
            USART1->DR = c;
        } else {
            USART1->CR1 &= ~USART_CR1_TXEIE;
        }
    }
    portYIELD_FROM_ISR(woken);
}

size_t uart_rx_read(uint8_t *buf, size_t max, TickType_t wait)
{
    return xStreamBufferReceive(sbRx, buf, max, wait);
}

void uart_rx_flush(void)
{
    uint8_t tmp[32];
    while (xStreamBufferReceive(sbRx, tmp, sizeof tmp, 0) > 0) {
    }
}

uint32_t uart_rx_overruns(void) { return rxOverruns; }

void uart_panic_write(const char *s)
{
    USART1->CR1 &= ~USART_CR1_TXEIE;
    while (*s) {
        while ((USART1->SR & USART_SR_TXE) == 0) {
        }
        USART1->DR = (uint8_t)*s++;
    }
    while ((USART1->SR & USART_SR_TC) == 0) {
    }
}

void log_printf(const char *fmt, ...)
{
    char line[200];
    const char *who = "main";
    uint32_t ms = (uint32_t)HAL_GetTick();
    int n;
    va_list ap;

    if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) {
        who = pcTaskGetName(NULL);
        ms = (uint32_t)xTaskGetTickCount();
    }
    n = snprintf(line, sizeof line, "%5lu.%03lu %-8s ", (unsigned long)(ms / 1000u),
                 (unsigned long)(ms % 1000u), who);
    if (n < 0) {
        return;
    }
    va_start(ap, fmt);
    int m = vsnprintf(line + n, sizeof line - (size_t)n - 2u, fmt, ap);
    va_end(ap);
    if (m < 0) {
        m = 0;
    }
    size_t len = (size_t)n + (size_t)m;
    if (len > sizeof line - 3u) {
        len = sizeof line - 3u;
    }
    line[len++] = '\r';
    line[len++] = '\n';
    uart_write(line, len);
}
