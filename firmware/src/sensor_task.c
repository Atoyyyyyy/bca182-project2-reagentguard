/*
 * sensor_task.c - SensorTask (P3, 1000 ms, vTaskDelayUntil).
 *
 *   every 1 s : AP3216C light + proximity (I2C2, mtxI2C2); door / access logic
 *   every 2 s : AHT21 temperature + humidity (software I2C, only user)
 *   every 1 s : drain qMotionWin (from MotionTask)
 *   every 5 s : build one aggregated telemetry_rec_t -> qTelemetry
 *               (never blocks; drop-oldest when the network is down)
 */
#include <math.h>
#include <string.h>

#include "app.h"
#include "sensors.h"
#include "uart_io.h"
#include "util.h"

typedef struct {
    /* environment */
    float t_sum, rh_sum;
    uint16_t env_n;
    /* light / proximity */
    float lux_sum;
    uint16_t lux_n;
    uint16_t prox_last, prox_max;
    bool prox_seen;
    /* motion */
    uint32_t mot_n;
    float mot_sum_dev2, mot_peak, tilt;
    uint16_t shocks;
    vec3_t accel, gyro;
    bool mot_seen;
} window_t;

static uint32_t s_dropped;

static void push_telemetry(const telemetry_rec_t *rec)
{
    if (xQueueSend(qTelemetry, rec, 0) != pdPASS) {
        telemetry_rec_t oldest;                  /* drop-oldest (PRD 5.2) */
        xQueueReceive(qTelemetry, &oldest, 0);
        s_dropped++;
        fault_set(FAULT_TEL_DROP);
        xQueueSend(qTelemetry, rec, 0);
    }
}

void SensorTask(void *arg)
{
    (void)arg;
    window_t w;
    telemetry_rec_t rec;
    bool ap_ok = false, aht_ok = false;
    bool door_open = false, prox_near = false, temp_high = false, rh_high = false;
    uint8_t door_cnt = 0, prox_cnt = 0;
    uint32_t seq = 0, n = 0, last_retry = 0;
    int ap_err = 0;
    TickType_t wake;

    memset(&w, 0, sizeof w);
    i2c2_scan();   /* evidence: expect 0x1E (AP3216C) and 0x68 (ICM-20608) */

    for (int i = 0; i < 3 && !ap_ok; i++) {
        ap_ok = ap3216c_init();
    }
    for (int i = 0; i < 3 && !aht_ok; i++) {
        aht_ok = aht21_init();
    }
    log_printf("AP3216C init %s, AHT21 init %s", ap_ok ? "OK" : "FAILED", aht_ok ? "OK" : "FAILED");
    if (!ap_ok) fault_set(FAULT_AP3216C);
    if (!aht_ok) fault_set(FAULT_AHT);

    wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(SENSOR_PERIOD_MS));
        uint32_t now = (uint32_t)xTaskGetTickCount();
        n++;
        app_alive(ALIVE_SENSOR);

        /* ---- retry failed sensors every 30 s (degraded mode, PRD 5.7) ---- */
        if ((!ap_ok || !aht_ok) && now - last_retry > 30000u) {
            last_retry = now;
            if (!ap_ok && (ap_ok = ap3216c_init())) { fault_clear(FAULT_AP3216C); log_printf("AP3216C recovered"); }
            if (!aht_ok && (aht_ok = aht21_init())) { fault_clear(FAULT_AHT); log_printf("AHT21 recovered"); }
        }

        /* ---- AP3216C: light + proximity, every 1 s ---- */
        if (ap_ok) {
            float lux;
            uint16_t ps;
            bool ps_valid;
            if (ap3216c_read(&lux, &ps, &ps_valid)) {
                ap_err = 0;
                w.lux_sum += lux;
                w.lux_n++;
                /* door: lux above threshold for DOOR_CONSEC samples */
                bool bright = lux > DOOR_OPEN_LUX;
                if (bright != door_open) {
                    if (++door_cnt >= DOOR_CONSEC) {
                        door_open = bright;
                        door_cnt = 0;
                        app_post_event(door_open ? EV_DOOR_OPEN : EV_DOOR_CLOSED, lux);
                    }
                } else {
                    door_cnt = 0;
                }
                if (ps_valid) {
                    w.prox_last = ps;
                    if (!w.prox_seen || ps > w.prox_max) w.prox_max = ps;
                    w.prox_seen = true;
                    bool near = ps > PROX_NEAR;
                    if (near != prox_near) {
                        if (++prox_cnt >= PROX_CONSEC) {
                            prox_near = near;
                            prox_cnt = 0;
                            if (prox_near) app_post_event(EV_ACCESS, (float)ps);
                        }
                    } else {
                        prox_cnt = 0;
                    }
                }
            } else if (++ap_err >= 5) {
                ap_err = 0;
                i2c2_recover();
            }
        }

        /* ---- AHT21: temperature + humidity, every 2 s ---- */
        if (aht_ok && (n % AHT_EVERY_N) == 0u) {
            float t, rh;
            if (aht21_read(&t, &rh)) {
                w.t_sum += t;
                w.rh_sum += rh;
                w.env_n++;
                if (!temp_high && t > TEMP_HIGH_C) { temp_high = true; app_post_event(EV_TEMP_HIGH, t); }
                else if (temp_high && t < TEMP_HIGH_C - TEMP_HYST_C) { temp_high = false; app_post_event(EV_TEMP_OK, t); }
                if (!rh_high && rh > RH_HIGH_PCT) { rh_high = true; app_post_event(EV_RH_HIGH, rh); }
                else if (rh_high && rh < RH_HIGH_PCT - RH_HYST_PCT) { rh_high = false; app_post_event(EV_RH_OK, rh); }
            }
        }

        /* ---- motion windows from MotionTask ---- */
        motion_win_t mw;
        while (xQueueReceive(qMotionWin, &mw, 0) == pdTRUE) {
            if (!mw.ok) continue;
            w.mot_seen = true;
            w.mot_n += mw.n;
            w.mot_sum_dev2 += mw.sum_dev2;
            if (mw.peak_g > w.mot_peak) w.mot_peak = mw.peak_g;
            w.shocks += mw.shocks;
            w.tilt = mw.tilt_deg;
            w.accel = mw.accel_g;
            w.gyro = mw.gyro_dps;
        }

        /* ---- every 5 s: one aggregated record ---- */
        if ((n % TELEMETRY_EVERY_N) == 0u) {
            memset(&rec, 0, sizeof rec);
            rec.seq = ++seq;
            rec.uptime_ms = now;
            rec.time_valid = time_tick_to_epoch(now, &rec.epoch_ms);
            rec.env_ok = w.env_n > 0;        /* stale -> null, never a repeated value */
            if (rec.env_ok) {
                rec.temp_c = w.t_sum / (float)w.env_n;
                rec.rh_pct = w.rh_sum / (float)w.env_n;
            }
            rec.lux_ok = w.lux_n > 0;
            if (rec.lux_ok) rec.lux = w.lux_sum / (float)w.lux_n;
            rec.prox_ok = w.prox_seen;
            rec.prox = w.prox_last;
            rec.prox_max = w.prox_max;
            rec.door_open = door_open;
            rec.motion_ok = w.mot_seen && w.mot_n > 0;
            if (rec.motion_ok) {
                rec.accel_g = w.accel;
                rec.gyro_dps = w.gyro;
                rec.vib_rms_g = sqrtf(w.mot_sum_dev2 / (float)w.mot_n);
                rec.peak_g = w.mot_peak;
                rec.tilt_deg = w.tilt;
            }
            rec.shock_count = w.shocks;
            rec.ok_aht = aht_ok;
            rec.ok_ap = ap_ok;
            rec.ok_icm = (fault_get() & FAULT_ICM) == 0u;
            rec.dropped = s_dropped;
            push_telemetry(&rec);

            char t[24], h[24], l[24];
            fmt_fixed(t, sizeof t, rec.env_ok ? rec.temp_c : NAN, 2);
            fmt_fixed(h, sizeof h, rec.env_ok ? rec.rh_pct : NAN, 1);
            fmt_fixed(l, sizeof l, rec.lux_ok ? rec.lux : NAN, 1);
            log_printf("rec #%lu T=%s C RH=%s %% lux=%s ps=%u door=%d shocks=%u q=%u",
                       (unsigned long)rec.seq, t, h, l, rec.prox, rec.door_open, rec.shock_count,
                       (unsigned)uxQueueMessagesWaiting(qTelemetry));
            memset(&w, 0, sizeof w);
        }
    }
}
