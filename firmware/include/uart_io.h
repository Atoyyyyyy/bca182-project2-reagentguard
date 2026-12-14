/*
 * uart_io.h - USART1 (ST-LINK virtual COM port, 115200 8N1).
 *
 * One UART carries two things, line by line:
 *   - diagnostic log lines (plain text, never start with '~')
 *   - serial-link frames for the MQTT transport (lines that start with '~',
 *     see link.h and bridge/serial_link.py)
 * TX: interrupt-driven through a stream buffer; a mutex keeps every line whole.
 * RX: interrupt -> stream buffer -> CommTask (only reader).
 */
#ifndef UART_IO_H
#define UART_IO_H

#include <stddef.h>
#include <stdint.h>
#include "FreeRTOS.h"

void     uart_io_init(void);                       /* before the scheduler */
void     uart_write(const char *data, size_t len); /* whole buffer, atomically */
size_t   uart_rx_read(uint8_t *buf, size_t max, TickType_t wait);
void     uart_rx_flush(void);
uint32_t uart_rx_overruns(void);
void     uart_panic_write(const char *s);          /* polled, for fault handlers */
void     uart_irq_handler(void);

/* printf-style log line: "<uptime s.ms> <task>: <text>\r\n". No %f (use fmt_fixed). */
void     log_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif /* UART_IO_H */
