/*
 * link.h - serial link transport for coreMQTT (net_if, PRD 6.3 Path 4).
 *
 * The board is the MQTT client (coreMQTT). Only the physical link differs from
 * Wi-Fi: MQTT bytes travel over USART1 / ST-LINK VCP to bridge/serial_link.py,
 * which pipes them to the broker's TCP port. Line protocol (ASCII):
 *   board -> PC : "~O\n"           open a TCP connection to the broker
 *                 "~C\n"           close it
 *                 "~M<base64>\n"   MQTT bytes (<= 512 raw bytes per line)
 *   PC -> board : "~U\n"           connection up
 *                 "~D\n"           connection down / failed
 *                 "~M<base64>\n"   MQTT bytes from the broker
 * Every other line is a plain diagnostic log line.
 */
#ifndef LINK_H
#define LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "transport_interface.h"

struct NetworkContext {
    int unused;
};

bool    link_open(uint32_t timeout_ms);   /* "~O", wait for "~U" */
void    link_close(void);                 /* "~C" */
bool    link_is_up(void);
int32_t link_recv(NetworkContext_t *ctx, void *buf, size_t n);
int32_t link_send(NetworkContext_t *ctx, const void *buf, size_t n);

#endif /* LINK_H */
