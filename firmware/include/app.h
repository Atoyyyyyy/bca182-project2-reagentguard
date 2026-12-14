/*
 * app.h - shared types, RTOS objects and task entry points (PRD 5.1-5.3).
 */
#ifndef APP_H
#define APP_H

#include <stdbool.h>
#include <stdint.h>
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "event_groups.h"
#include "timers.h"
#include "app_config.h"

/* ------------------------------------------------------------------ */
/* Telemetry record: SensorTask -> qTelemetry -> CommTask (5 s window) */
/* ------------------------------------------------------------------ */
typedef struct { float x, y, z; } vec3_t;

typedef struct {
    uint32_t seq;
    uint32_t uptime_ms;
    uint64_t epoch_ms;          /* valid only if time_valid */
    bool     time_valid;
    /* environment (AHT21) */
    bool     env_ok;            /* false -> temperature/humidity published as null */
    float    temp_c, rh_pct;
    /* light / proximity (AP3216C) */
    bool     lux_ok, prox_ok;
    float    lux;
    uint16_t prox, prox_max;
    bool     door_open;
    /* motion (ICM-20608) */
    bool     motion_ok;
    vec3_t   accel_g, gyro_dps;
    float    vib_rms_g, peak_g, tilt_deg;
    uint16_t shock_count;
    /* health */
    bool     ok_aht, ok_ap, ok_icm;
    uint32_t dropped;
} telemetry_rec_t;

/* 1 s motion window: MotionTask -> qMotionWin -> SensorTask */
typedef struct {
    bool     ok;
    uint16_t n;                 /* samples in window */
    float    sum_dev2;          /* sum of (|a|-1g)^2 */
    float    peak_g;
    float    tilt_deg;
    uint16_t shocks;
    vec3_t   accel_g, gyro_dps; /* last sample */
} motion_win_t;

/* ------------------------------------------------------------------ */
/* Events (sensor/motion -> ControlTask -> CommTask "event" topic)     */
/* ------------------------------------------------------------------ */
typedef enum {
    EV_TEMP_HIGH = 0, EV_TEMP_OK, EV_RH_HIGH, EV_RH_OK,
    EV_DOOR_OPEN, EV_DOOR_CLOSED, EV_DOOR_TOO_LONG, EV_ACCESS,
    EV_SHOCK, EV_TILT, EV_TILT_CLEAR, EV_BUTTON,
    EV_COUNT
} event_type_t;

const char *event_name(uint8_t type);
const char *event_unit(uint8_t type);

/* ------------------------------------------------------------------ */
/* Commands (CommTask -> qControlIn -> ControlTask)                    */
/* ------------------------------------------------------------------ */
#define CMD_MAX_JSON 256
typedef enum { CMD_INDICATOR = 0, CMD_BUZZER, CMD_ALARM, CMD_UNKNOWN } cmd_kind_t;

typedef enum { CIN_CMD = 0, CIN_EVENT } cin_kind_t;

typedef struct {
    uint8_t kind;                       /* cin_kind_t */
    union {
        struct {
            uint8_t  topic;             /* cmd_kind_t from topic suffix */
            bool     retained;
            uint16_t len;               /* original payload length */
            uint32_t rx_tick;
            char     json[CMD_MAX_JSON + 1];
        } cmd;
        struct {
            uint8_t  type;              /* event_type_t */
            float    value;
            uint32_t tick;
        } ev;
    } u;
} control_in_t;

/* ------------------------------------------------------------------ */
/* Output state (owned by ControlTask; PRD 7.6)                        */
/* ------------------------------------------------------------------ */
typedef enum { IND_OFF = 0, IND_ON, IND_BLINK, IND_AUTO } ind_mode_t;
typedef enum { BUZ_OFF = 0, BUZ_BEEP, BUZ_LOCATE, BUZ_ALARM, BUZ_REMINDER, BUZ_WARN, BUZ_CLICK } buz_state_t;
typedef enum { OWNER_AUTO = 0, OWNER_REMOTE, OWNER_LOCAL } owner_t;
typedef enum { SRC_AUTO = 0, SRC_REMOTE, SRC_LOCAL } source_t;

typedef struct {
    /* actual (read back from the output driver / GPIO ODR) */
    uint8_t  indicator;         /* ind_mode_t */
    uint16_t blink_ms;
    bool     led_red, led_blue; /* physical LED on? */
    uint8_t  buzzer;            /* buz_state_t */
    bool     buzzer_on;         /* physical pin */
    bool     alarm_armed;
    uint8_t  owner;             /* owner_t */
    uint16_t override_s_left;
    /* requested (last accepted request) */
    uint8_t  req_indicator;
    bool     req_armed;
    uint8_t  req_source;        /* source_t */
    char     req_cmd_id[33];
} output_state_t;

/* ------------------------------------------------------------------ */
/* Outbound messages (ControlTask -> qOutbound -> CommTask)            */
/* ------------------------------------------------------------------ */
typedef enum { OUT_ACK = 0, OUT_EVENT, OUT_STATUS } out_kind_t;

typedef enum {
    RJ_NONE = 0, RJ_PAYLOAD_TOO_LARGE, RJ_RETAINED, RJ_MALFORMED_JSON, RJ_BAD_VERSION,
    RJ_MISSING_FIELD, RJ_WRONG_DEVICE, RJ_BAD_TYPE, RJ_UNKNOWN_FIELD, RJ_UNKNOWN_VALUE,
    RJ_OUT_OF_RANGE, RJ_DUPLICATE_ID, RJ_RATE_LIMITED, RJ_LOCAL_OVERRIDE, RJ_UNKNOWN_COMMAND,
    RJ_COUNT
} reject_t;
const char *reject_name(uint8_t r);

typedef struct {
    uint8_t kind;                       /* out_kind_t */
    union {
        struct {
            bool     has_id;
            char     cmd_id[33];
            uint8_t  command;           /* cmd_kind_t */
            bool     accepted;
            uint8_t  reason;            /* reject_t */
            char     requested[72];     /* JSON object text, or "null" */
            uint16_t apply_ms;
            uint32_t tick;
            output_state_t actual;
        } ack;
        struct {
            uint8_t  type;
            float    value;
            uint32_t tick;
        } ev;
    } u;
} out_msg_t;

/* ------------------------------------------------------------------ */
/* RTOS objects (created in main.c before the scheduler starts)        */
/* ------------------------------------------------------------------ */
extern QueueHandle_t     qTelemetry;    /* SensorTask -> CommTask, 60 x telemetry_rec_t */
extern QueueHandle_t     qMotionWin;    /* MotionTask -> SensorTask, 8 x motion_win_t */
extern QueueHandle_t     qControlIn;    /* CommTask/Sensor/Motion -> ControlTask */
extern QueueHandle_t     qOutbound;     /* ControlTask -> CommTask */
extern QueueHandle_t     mbOutputState; /* length-1 mailbox, ControlTask -> CommTask */
extern EventGroupHandle_t egNet;        /* CommTask -> everyone */
#define NET_LINK_UP  (1u << 0)
#define NET_MQTT_UP  (1u << 1)
#define NET_TIME_OK  (1u << 2)

extern TaskHandle_t hControlTask, hMotionTask, hSensorTask, hCommTask, hHealthTask;

/* ControlTask notification bits */
#define CTL_BIT_BTN_LEFT   (1u << 0)
#define CTL_BIT_BTN_DOWN   (1u << 1)
#define CTL_BIT_BTN_RIGHT  (1u << 2)
#define CTL_BIT_BTN_UP     (1u << 3)
#define CTL_BIT_QUEUE      (1u << 4)
#define CTL_BIT_LOCAL_END  (1u << 5)
/* MotionTask notification bits */
#define MOT_BIT_RECAL      (1u << 0)

/* Task heartbeat (HealthTask feeds the IWDG only if all are alive) */
typedef enum { ALIVE_CONTROL = 0, ALIVE_MOTION, ALIVE_SENSOR, ALIVE_COMM, ALIVE_COUNT } alive_id_t;
void app_alive(alive_id_t id);

/* Fault bits (PRD 5.7), reported in status */
#define FAULT_AHT        (1u << 0)
#define FAULT_AP3216C    (1u << 1)
#define FAULT_ICM        (1u << 2)
#define FAULT_I2C_RECOV  (1u << 3)
#define FAULT_HSE        (1u << 4)
#define FAULT_TEL_DROP   (1u << 5)
#define FAULT_UART_OVR   (1u << 6)
#define FAULT_CTLQ_FULL  (1u << 7)
void     fault_set(uint32_t bits);
void     fault_clear(uint32_t bits);
uint32_t fault_get(void);

/* Boot information */
extern uint32_t    g_boot_id;
extern const char *g_reset_cause;

/* Send an event to ControlTask (never blocks). */
void app_post_event(uint8_t type, float value);

/* Task entry points */
void ControlTask(void *arg);
void MotionTask(void *arg);
void SensorTask(void *arg);
void CommTask(void *arg);
void HealthTask(void *arg);

/* Called by EXTI ISR */
void control_button_isr(uint16_t gpio_pin);

#endif /* APP_H */
