/*
 * util.c - see util.h
 */
#include "util.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

/* ------------------------------------------------------------------ */
/* Time                                                                */
/* ------------------------------------------------------------------ */
static uint64_t s_offset_ms;   /* epoch_ms - tick */
static bool s_time_valid;

void time_set_epoch_ms(uint64_t epoch_ms)
{
    uint32_t tick = (uint32_t)xTaskGetTickCount();
    taskENTER_CRITICAL();
    s_offset_ms = epoch_ms - (uint64_t)tick;
    s_time_valid = true;
    taskEXIT_CRITICAL();
}

bool time_tick_to_epoch(uint32_t tick, uint64_t *epoch_ms)
{
    bool ok;
    uint64_t off;
    taskENTER_CRITICAL();
    ok = s_time_valid;
    off = s_offset_ms;
    taskEXIT_CRITICAL();
    *epoch_ms = ok ? off + (uint64_t)tick : 0u;
    return ok;
}

bool time_is_valid(void)
{
    return s_time_valid;
}

/* ------------------------------------------------------------------ */
/* Number formatting                                                   */
/* ------------------------------------------------------------------ */
int fmt_fixed(char *out, size_t cap, float v, int decimals)
{
    static const uint32_t p10[] = {1u, 10u, 100u, 1000u, 10000u};
    if (decimals < 0) decimals = 0;
    if (decimals > 4) decimals = 4;
    if (!isfinite(v)) {
        return snprintf(out, cap, "null");
    }
    bool neg = v < 0.0f;
    float a = neg ? -v : v;
    if (a > 2.0e9f) a = 2.0e9f;
    uint32_t scale = p10[decimals];
    uint64_t q = (uint64_t)((double)a * (double)scale + 0.5);
    uint32_t ip = (uint32_t)(q / scale);
    uint32_t fp = (uint32_t)(q % scale);
    if (q == 0u) neg = false;   /* no "-0.00" */
    if (decimals == 0) {
        return snprintf(out, cap, "%s%lu", neg ? "-" : "", (unsigned long)ip);
    }
    return snprintf(out, cap, "%s%lu.%0*lu", neg ? "-" : "", (unsigned long)ip, decimals,
                    (unsigned long)fp);
}

/* ------------------------------------------------------------------ */
/* JSON writer                                                         */
/* ------------------------------------------------------------------ */
static void jw_put(jw_t *w, const char *s, size_t n)
{
    if (w->overflow || w->len + n + 1u > w->cap) {
        w->overflow = true;
        return;
    }
    memcpy(w->buf + w->len, s, n);
    w->len += n;
}

static void jw_puts(jw_t *w, const char *s) { jw_put(w, s, strlen(s)); }

static void jw_put_escaped(jw_t *w, const char *s)
{
    jw_put(w, "\"", 1);
    for (; *s; s++) {
        char c = *s;
        if (c == '"' || c == '\\') {
            char e[2] = {'\\', c};
            jw_put(w, e, 2);
        } else if ((unsigned char)c < 0x20u) {
            jw_put(w, "?", 1);
        } else {
            jw_put(w, &c, 1);
        }
    }
    jw_put(w, "\"", 1);
}

static void jw_key(jw_t *w, const char *key)
{
    if (!w->first[w->depth]) {
        jw_put(w, ",", 1);
    }
    w->first[w->depth] = false;
    if (key) {
        jw_put_escaped(w, key);
        jw_put(w, ":", 1);
    }
}

void jw_init(jw_t *w, char *buf, size_t cap)
{
    memset(w, 0, sizeof *w);
    w->buf = buf;
    w->cap = cap;
    w->first[0] = true;
}

void jw_obj_begin(jw_t *w, const char *key)
{
    if (w->len > 0u || key) {
        jw_key(w, key);
    }
    jw_put(w, "{", 1);
    if (w->depth < 4u) w->depth++;
    w->first[w->depth] = true;
}

void jw_obj_end(jw_t *w)
{
    jw_put(w, "}", 1);
    if (w->depth > 0u) w->depth--;
}

void jw_str(jw_t *w, const char *key, const char *val)
{
    jw_key(w, key);
    if (val) jw_put_escaped(w, val);
    else jw_puts(w, "null");
}

void jw_int(jw_t *w, const char *key, int32_t val)
{
    char t[16];
    jw_key(w, key);
    snprintf(t, sizeof t, "%ld", (long)val);
    jw_puts(w, t);
}

void jw_uint(jw_t *w, const char *key, uint32_t val)
{
    char t[16];
    jw_key(w, key);
    snprintf(t, sizeof t, "%lu", (unsigned long)val);
    jw_puts(w, t);
}

void jw_u64(jw_t *w, const char *key, uint64_t val)
{
    /* newlib-nano printf has no %llu: print in two parts */
    char t[24];
    uint32_t hi = (uint32_t)(val / 1000000000ull);
    uint32_t lo = (uint32_t)(val % 1000000000ull);
    jw_key(w, key);
    if (hi) snprintf(t, sizeof t, "%lu%09lu", (unsigned long)hi, (unsigned long)lo);
    else snprintf(t, sizeof t, "%lu", (unsigned long)lo);
    jw_puts(w, t);
}

void jw_float(jw_t *w, const char *key, float val, int decimals)
{
    char t[24];
    jw_key(w, key);
    fmt_fixed(t, sizeof t, val, decimals);
    jw_puts(w, t);
}

void jw_bool(jw_t *w, const char *key, bool val)
{
    jw_key(w, key);
    jw_puts(w, val ? "true" : "false");
}

void jw_null(jw_t *w, const char *key)
{
    jw_key(w, key);
    jw_puts(w, "null");
}

void jw_raw(jw_t *w, const char *key, const char *raw_json)
{
    jw_key(w, key);
    jw_puts(w, raw_json);
}

bool jw_done(jw_t *w)
{
    if (w->len < w->cap) {
        w->buf[w->len] = '\0';
    } else if (w->cap) {
        w->buf[w->cap - 1u] = '\0';
    }
    return !w->overflow;
}

/* ------------------------------------------------------------------ */
/* base64                                                              */
/* ------------------------------------------------------------------ */
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

size_t b64_encode(const uint8_t *in, size_t n, char *out)
{
    size_t o = 0;
    size_t i = 0;
    while (i + 2u < n) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | in[i + 2];
        out[o++] = B64[(v >> 18) & 63u];
        out[o++] = B64[(v >> 12) & 63u];
        out[o++] = B64[(v >> 6) & 63u];
        out[o++] = B64[v & 63u];
        i += 3u;
    }
    if (i < n) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1u < n) v |= (uint32_t)in[i + 1] << 8;
        out[o++] = B64[(v >> 18) & 63u];
        out[o++] = B64[(v >> 12) & 63u];
        out[o++] = (i + 1u < n) ? B64[(v >> 6) & 63u] : '=';
        out[o++] = '=';
    }
    return o;
}

static int b64_val(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

int b64_decode(const char *in, size_t n, uint8_t *out, size_t cap)
{
    size_t o = 0;
    if (n % 4u) return -1;
    for (size_t i = 0; i < n; i += 4u) {
        int a = b64_val(in[i]);
        int b = b64_val(in[i + 1]);
        int c = (in[i + 2] == '=') ? 0 : b64_val(in[i + 2]);
        int d = (in[i + 3] == '=') ? 0 : b64_val(in[i + 3]);
        if (a < 0 || b < 0 || c < 0 || d < 0) return -1;
        uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12) | ((uint32_t)c << 6) | (uint32_t)d;
        size_t k = (in[i + 2] == '=') ? 1u : (in[i + 3] == '=') ? 2u : 3u;
        if (o + k > cap) return -1;
        out[o++] = (uint8_t)(v >> 16);
        if (k > 1u) out[o++] = (uint8_t)(v >> 8);
        if (k > 2u) out[o++] = (uint8_t)v;
    }
    return (int)o;
}
