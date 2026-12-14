/*
 * util.h - time keeping (epoch from /time topic), number formatting without
 * float printf, a tiny JSON writer, base64.
 */
#ifndef UTIL_H
#define UTIL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- Wall-clock time: epoch_ms = tick + offset, set from bca182/<gid>/time ---- */
void time_set_epoch_ms(uint64_t epoch_ms);
bool time_tick_to_epoch(uint32_t tick, uint64_t *epoch_ms);   /* false if never synced */
bool time_is_valid(void);

/* ---- Fixed-point float -> text ("-12.345"), returns chars written. No malloc. ---- */
int fmt_fixed(char *out, size_t cap, float v, int decimals);

/* ---- JSON writer (no malloc, auto commas, max nesting 4) ---- */
typedef struct {
    char  *buf;
    size_t cap;
    size_t len;
    bool   overflow;
    uint8_t depth;
    bool   first[5];
} jw_t;

void jw_init(jw_t *w, char *buf, size_t cap);
void jw_obj_begin(jw_t *w, const char *key);    /* key NULL for the root */
void jw_obj_end(jw_t *w);
void jw_str(jw_t *w, const char *key, const char *val);
void jw_int(jw_t *w, const char *key, int32_t val);
void jw_uint(jw_t *w, const char *key, uint32_t val);
void jw_u64(jw_t *w, const char *key, uint64_t val);
void jw_float(jw_t *w, const char *key, float val, int decimals);
void jw_bool(jw_t *w, const char *key, bool val);
void jw_null(jw_t *w, const char *key);
void jw_raw(jw_t *w, const char *key, const char *raw_json);
bool jw_done(jw_t *w);   /* NUL-terminates; false if the buffer overflowed */

/* ---- base64 (RFC 4648, with padding) ---- */
size_t b64_encode(const uint8_t *in, size_t n, char *out);          /* out >= 4*ceil(n/3) */
int    b64_decode(const char *in, size_t n, uint8_t *out, size_t cap); /* -1 on error */

#endif /* UTIL_H */
