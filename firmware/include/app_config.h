/*
 * app_config.h - ReagentGuard operating conditions and identifiers.
 * Values follow docs/PRD.md section 2.4. Change them here, rebuild, re-flash.
 */
#ifndef APP_CONFIG_H
#define APP_CONFIG_H

#define FW_VERSION "0.3.0"

/* ---- Identity / topics (PRD 7.1). GROUP_ID: lowercase [a-z0-9-], no '/', '+', '#'.
 * It must match GROUP_ID in backend/.env. ---- */
#ifndef APP_GROUP_ID
#define APP_GROUP_ID "reagentguard"
#endif
#define APP_DEVICE_ID "spark-" APP_GROUP_ID "-01"
#define TOPIC_ROOT    "bca182/" APP_GROUP_ID

/* ---- Thresholds (PRD 2.4) ---- */
#define TEMP_HIGH_C            32.0f   /* degC; room is ~29.5 degC, warm finger reaches ~33 */
#define TEMP_HYST_C            0.5f
#define RH_HIGH_PCT            90.0f   /* %RH; room is ~83 %RH (tropical), a breath exceeds 90 */
#define RH_HYST_PCT            2.0f
#define DOOR_OPEN_LUX          10.0f   /* calibrated 2026-12-14: room 0.3-0.7 lux, phone torch 19.7-27.3 lux */
#define DOOR_CONSEC            2       /* consecutive 1 s samples to change door state */
#define DOOR_OPEN_TOO_LONG_S   60      /* then a reminder beep ... */
#define DOOR_REMINDER_EVERY_S  10      /* ... every 10 s while still open */
#define PROX_NEAR              150     /* calibrated 2026-12-14: idle 0-10, hover 2-3 cm ~20, palm over sensor 298-343 */
#define PROX_CONSEC            2
#define SHOCK_G                0.5f    /* | |a| - 1 g | above this = shock */
#define SHOCK_LOCKOUT_MS       2000
#define TILT_DEG               15.0f   /* from the rest vector captured at boot */
#define TILT_CLEAR_DEG         12.0f
#define TILT_HOLD_MS           2000
#define LOCAL_HOLD_S           60      /* button press -> LOCAL owner for 60 s (PRD 7.6) */
#define DOWN_LONG_MS           3000    /* DOWN long-press ends LOCAL override */
#define BTN_RELEASE_MS         50      /* a new press needs the button up this long (rejects release bounce) */
#define ALARM_REPEAT_MS        2000    /* tilt alarm repeats while tilted, until RIGHT / remote SILENCE */
#define WARN_REPEAT_MS         10000   /* temperature/humidity warning repeats until silenced or cleared */

/* ---- Timing (PRD 5.4) ---- */
#define SENSOR_PERIOD_MS       1000    /* AP3216C every 1 s */
#define AHT_EVERY_N            2       /* AHT21 every 2 s */
#define TELEMETRY_EVERY_N      5       /* one aggregated record every 5 s */
#define MOTION_PERIOD_MS       20      /* ICM-20608 at 50 Hz */
#define STATUS_HEARTBEAT_S     30
#define MQTT_KEEPALIVE_S       30
#define TELEMETRY_MIN_GAP_MS   200     /* backlog flush <= 5 msg/s */

/* ---- Safety nets ---- */
#define APP_USE_IWDG           1       /* independent watchdog, ~8-16 s, fed by HealthTask */
#define ALIVE_TIMEOUT_MS       8000    /* a task that has not checked in for this long is hung */

#endif /* APP_CONFIG_H */
