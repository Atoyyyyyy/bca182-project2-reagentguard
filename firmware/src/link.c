/*
 * link.c - see link.h. Runs entirely in CommTask context (single caller).
 */
#include "link.h"

#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "uart_io.h"
#include "util.h"

#define LINE_MAX   720           /* "~M" + base64(512) = 686 chars */
#define FIFO_SIZE  2048
#define CHUNK      512

static char     s_line[LINE_MAX];
static size_t   s_line_len;
static bool     s_line_overflow;
static uint8_t  s_fifo[FIFO_SIZE];
static size_t   s_head, s_tail;   /* head = write, tail = read */
static volatile bool s_up;
static char     s_tx[2 + 4 * ((CHUNK + 2) / 3) + 2];
static uint8_t  s_dec[CHUNK + 4];

static size_t fifo_count(void) { return (s_head + FIFO_SIZE - s_tail) % FIFO_SIZE; }

static void fifo_put(const uint8_t *d, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        size_t next = (s_head + 1u) % FIFO_SIZE;
        if (next == s_tail) {          /* overflow: corrupt stream, force reconnect */
            s_up = false;
            return;
        }
        s_fifo[s_head] = d[i];
        s_head = next;
    }
}

static void handle_line(void)
{
    if (s_line_len < 2u || s_line[0] != '~') {
        return;                        /* not a link line (e.g. typed text) */
    }
    switch (s_line[1]) {
    case 'U':
        s_up = true;
        break;
    case 'D':
        s_up = false;
        break;
    case 'M': {
        int n = b64_decode(&s_line[2], s_line_len - 2u, s_dec, sizeof s_dec);
        if (n > 0 && s_up) {
            fifo_put(s_dec, (size_t)n);
        } else if (n < 0) {
            s_up = false;              /* corrupted line: resync with a fresh session */
        }
        break;
    }
    default:
        break;
    }
}

/* Move raw UART bytes into lines; wait at most `wait` ticks for the first byte. */
static void pump(TickType_t wait)
{
    uint8_t tmp[64];
    size_t n = uart_rx_read(tmp, sizeof tmp, wait);
    while (n > 0u) {
        for (size_t i = 0; i < n; i++) {
            char c = (char)tmp[i];
            if (c == '\r') continue;
            if (c == '\n') {
                if (!s_line_overflow) handle_line();
                s_line_len = 0;
                s_line_overflow = false;
            } else if (s_line_len < LINE_MAX) {
                s_line[s_line_len++] = c;
            } else {
                s_line_overflow = true;
            }
        }
        n = uart_rx_read(tmp, sizeof tmp, 0);
    }
}

bool link_open(uint32_t timeout_ms)
{
    s_up = false;
    s_head = s_tail = 0;
    s_line_len = 0;
    uart_write("~O\n", 3);
    TickType_t t0 = xTaskGetTickCount();
    while (!s_up && (xTaskGetTickCount() - t0) < pdMS_TO_TICKS(timeout_ms)) {
        pump(pdMS_TO_TICKS(50));
    }
    return s_up;
}

void link_close(void)
{
    uart_write("~C\n", 3);
    s_up = false;
}

bool link_is_up(void)
{
    pump(0);
    return s_up;
}

int32_t link_recv(NetworkContext_t *ctx, void *buf, size_t n)
{
    (void)ctx;
    if (fifo_count() == 0u) {
        pump(pdMS_TO_TICKS(10));       /* short blocking wait, no busy loop */
    }
    size_t avail = fifo_count();
    if (avail == 0u) {
        return s_up ? 0 : -1;
    }
    size_t k = avail < n ? avail : n;
    uint8_t *out = (uint8_t *)buf;
    for (size_t i = 0; i < k; i++) {
        out[i] = s_fifo[s_tail];
        s_tail = (s_tail + 1u) % FIFO_SIZE;
    }
    return (int32_t)k;
}

int32_t link_send(NetworkContext_t *ctx, const void *buf, size_t n)
{
    (void)ctx;
    const uint8_t *p = (const uint8_t *)buf;
    size_t left = n;
    if (!s_up) {
        return -1;
    }
    while (left > 0u) {
        size_t k = left > CHUNK ? CHUNK : left;
        size_t m = 0;
        s_tx[m++] = '~';
        s_tx[m++] = 'M';
        m += b64_encode(p, k, &s_tx[m]);
        s_tx[m++] = '\n';
        uart_write(s_tx, m);           /* one whole line under the TX mutex */
        p += k;
        left -= k;
    }
    return (int32_t)n;
}
