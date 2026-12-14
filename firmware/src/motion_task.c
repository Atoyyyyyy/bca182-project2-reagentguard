/*
 * motion_task.c - MotionTask (P4, 20 ms / 50 Hz, vTaskDelayUntil).
 *
 * Reads the ICM-20608 on the shared I2C2 bus (mtxI2C2), derives:
 *   dev   = | |a| - 1 g |           -> vibration RMS / peak, SHOCK events
 *   tilt  = angle(low-pass a, rest)  -> TILT / TILT_CLEAR events
 * Sends one motion_win_t per second to SensorTask (qMotionWin) and posts
 * events to ControlTask (qControlIn).
 */
#include <math.h>
#include <string.h>

#include "app.h"
#include "sensors.h"
#include "uart_io.h"
#include "util.h"

static float vlen(vec3_t v) { return sqrtf(v.x * v.x + v.y * v.y + v.z * v.z); }

static float angle_deg(vec3_t a, vec3_t b)
{
    float la = vlen(a), lb = vlen(b);
    if (la < 1e-3f || lb < 1e-3f) {
        return 0.0f;
    }
    float c = (a.x * b.x + a.y * b.y + a.z * b.z) / (la * lb);
    if (c > 1.0f) c = 1.0f;
    if (c < -1.0f) c = -1.0f;
    return acosf(c) * 57.29578f;
}

void MotionTask(void *arg)
{
    (void)arg;
    icm_sample_t s;
    motion_win_t win;
    vec3_t g_lp = {0, 0, 1}, rest = {0, 0, 1};
    float rest_mag = 1.0f;   /* |a| at rest: removes the sensor's static scale offset (~1.04 g measured) */
    bool ok = false, have_rest = false, tilt_active = false;
    uint32_t last_shock = 0, tilt_since = 0, last_init_try = 0;
    uint8_t who = 0;
    int consec_err = 0, rest_n = 0;
    vec3_t rest_acc = {0, 0, 0};
    TickType_t wake;

    memset(&win, 0, sizeof win);

    /* PRD 5.6 step 3: up to 3 init attempts, then degraded mode */
    for (int i = 0; i < 3 && !ok; i++) {
        ok = icm20608_init(&who);
        app_alive(ALIVE_MOTION);
    }
    log_printf("ICM-20608 init %s (WHO_AM_I=0x%02X, expect 0xAF)", ok ? "OK" : "FAILED", who);
    if (!ok) {
        fault_set(FAULT_ICM);
    }
    last_init_try = (uint32_t)xTaskGetTickCount();
    wake = xTaskGetTickCount();

    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(MOTION_PERIOD_MS));
        uint32_t now = (uint32_t)xTaskGetTickCount();
        app_alive(ALIVE_MOTION);

        /* DOWN short-press from ControlTask: re-capture the rest vector */
        uint32_t nbits = 0;
        if (xTaskNotifyWait(0, 0xFFFFFFFFu, &nbits, 0) == pdTRUE && (nbits & MOT_BIT_RECAL)) {
            have_rest = false;
            rest_n = 0;
            rest_acc.x = rest_acc.y = rest_acc.z = 0;
            log_printf("tilt rest vector: re-capturing");
        }

        if (!ok) {
            if (now - last_init_try > 30000u) {   /* retry every 30 s */
                last_init_try = now;
                ok = icm20608_init(&who);
                if (ok) {
                    fault_clear(FAULT_ICM);
                    log_printf("ICM-20608 recovered");
                    wake = xTaskGetTickCount();
                }
            }
        } else if (!icm20608_read(&s)) {
            if (++consec_err >= 5) {             /* PRD 5.7: bus recovery */
                consec_err = 0;
                i2c2_recover();
            }
        } else {
            consec_err = 0;
            vec3_t a = s.accel_g;
            float dev = fabsf(vlen(a) - rest_mag);

            /* low-pass gravity estimate */
            g_lp.x += 0.1f * (a.x - g_lp.x);
            g_lp.y += 0.1f * (a.y - g_lp.y);
            g_lp.z += 0.1f * (a.z - g_lp.z);

            if (!have_rest) {                    /* average the first 1 s at rest */
                rest_acc.x += a.x; rest_acc.y += a.y; rest_acc.z += a.z;
                if (++rest_n >= 50) {
                    rest.x = rest_acc.x / 50.0f;
                    rest.y = rest_acc.y / 50.0f;
                    rest.z = rest_acc.z / 50.0f;
                    rest_mag = vlen(rest);
                    g_lp = rest;
                    have_rest = true;
                    char t[3][16];
                    fmt_fixed(t[0], 16, rest.x, 3);
                    fmt_fixed(t[1], 16, rest.y, 3);
                    fmt_fixed(t[2], 16, rest.z, 3);
                    log_printf("tilt rest vector (g): %s %s %s", t[0], t[1], t[2]);
                }
            }
            float tilt = have_rest ? angle_deg(g_lp, rest) : 0.0f;

            /* SHOCK: deviation above threshold, 2 s lockout */
            if (dev > SHOCK_G && (now - last_shock) >= SHOCK_LOCKOUT_MS) {
                last_shock = now;
                win.shocks++;
                app_post_event(EV_SHOCK, dev);
            }
            /* TILT: sustained for TILT_HOLD_MS, clears below TILT_CLEAR_DEG */
            if (have_rest && tilt > TILT_DEG) {
                if (tilt_since == 0) tilt_since = now ? now : 1;
                if (!tilt_active && (now - tilt_since) >= TILT_HOLD_MS) {
                    tilt_active = true;
                    app_post_event(EV_TILT, tilt);
                }
            } else {
                tilt_since = 0;
                if (tilt_active && tilt < TILT_CLEAR_DEG) {
                    tilt_active = false;
                    app_post_event(EV_TILT_CLEAR, tilt);
                }
            }

            win.ok = true;
            win.n++;
            win.sum_dev2 += dev * dev;
            if (dev > win.peak_g) win.peak_g = dev;
            win.tilt_deg = tilt;
            win.accel_g = s.accel_g;
            win.gyro_dps = s.gyro_dps;
        }

        /* every 1 s: hand the window to SensorTask (drop if it is behind) */
        static uint8_t tick_in_win = 0;
        if (++tick_in_win >= (1000 / MOTION_PERIOD_MS)) {
            tick_in_win = 0;
            win.ok = ok && win.n > 0;
            xQueueSend(qMotionWin, &win, 0);
            memset(&win, 0, sizeof win);
        }
    }
}
