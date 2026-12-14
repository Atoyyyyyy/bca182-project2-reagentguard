/*
 * control_task.c - ControlTask (P5, event-driven, <= 10 ms wait).
 *
 * Sole owner of every output (LED red/blue, buzzer) - so outputs need no mutex.
 * Inputs:
 *   - button bits from the EXTI ISRs (direct-to-task notification)
 *   - qControlIn: commands (from CommTask) and events (Sensor/Motion)
 *   - CTL_BIT_LOCAL_END from the local-override software timer
 * Outputs:
 *   - qOutbound: acks, events, status-change requests (to CommTask)
 *   - mbOutputState: actual + requested state mailbox (xQueueOverwrite)
 *
 * Command validation steps 1-10 and the priority rule follow PRD 7.5 / 7.6.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "board.h"
#include "core_json.h"
#include "uart_io.h"
#include "util.h"

/* ---------------- state ---------------- */
static uint8_t  s_ind = IND_AUTO;
static uint16_t s_blink = 500;
static uint8_t  s_owner = OWNER_AUTO;
static bool     s_armed = true;
static uint8_t  s_req_ind = IND_AUTO;
static bool     s_req_armed = true;
static uint8_t  s_req_src = SRC_AUTO;
static char     s_req_id[33];
static TimerHandle_t s_local_timer;
static uint32_t s_local_until;

/* scenario conditions (from events) */
static bool     c_temp, c_rh, c_door, c_tilt, c_door_silenced, c_door_too_long_sent, c_alarm_silenced;
static uint32_t c_door_since, c_last_shock, c_last_reminder, c_last_alarm_beep;
static const uint16_t PAT_WARN[]  = {60, 120, 60};
static const uint16_t PAT_ALARM[] = {200, 100, 200, 100, 200};

/* buzzer pattern engine: seg[] = on, off, on, off, ... (ms) */
static uint16_t s_seg[8];
static uint8_t  s_nseg, s_seg_idx;
static uint32_t s_seg_t0;
static uint8_t  s_buz = BUZ_OFF;
static const uint8_t BUZ_PRIO[] = {0, 3, 3, 4, 2, 2, 1}; /* OFF BEEP LOCATE ALARM REMINDER WARN CLICK */

/* command history */
static char     s_seen_ids[16][33];
static uint8_t  s_seen_next;
static uint32_t s_arrivals[30];
static uint8_t  s_arr_next;

static control_in_t s_in;   /* large; static to keep the task stack small */

static const char *const IND_NAMES[] = {"OFF", "ON", "BLINK", "AUTO"};
static const char *const BUZ_NAMES[] = {"OFF", "BEEP", "LOCATE", "ALARM", "REMINDER", "WARN", "CLICK"};

/* ---------------- buzzer ---------------- */
static void buz_stop(void)
{
    s_buz = BUZ_OFF;
    s_nseg = 0;
    board_buzzer(false);
}

static void buz_play(uint8_t kind, const uint16_t *seg, uint8_t n, uint32_t now)
{
    if (s_buz != BUZ_OFF && BUZ_PRIO[s_buz] > BUZ_PRIO[kind]) {
        return;   /* a more important pattern is playing */
    }
    if (n > 8u) n = 8u;
    memcpy(s_seg, seg, n * sizeof(uint16_t));
    s_nseg = n;
    s_seg_idx = 0;
    s_seg_t0 = now;
    s_buz = kind;
    board_buzzer(true);
}

static void buz_update(uint32_t now)
{
    while (s_buz != BUZ_OFF && (now - s_seg_t0) >= s_seg[s_seg_idx]) {
        s_seg_t0 += s_seg[s_seg_idx];
        if (++s_seg_idx >= s_nseg) {
            buz_stop();
            return;
        }
        board_buzzer((s_seg_idx % 2u) == 0u);
    }
}

static void click(uint32_t now)
{
    static const uint16_t p[] = {25};
    buz_play(BUZ_CLICK, p, 1, now);
}

/* ---------------- LED ---------------- */
static void led_update(uint32_t now)
{
    bool r = false, b = false;
    switch (s_ind) {
    case IND_OFF:
        break;
    case IND_ON:
        b = true;
        break;
    case IND_BLINK:
        b = ((now / s_blink) % 2u) == 0u;
        break;
    default: { /* AUTO: show the scenario status */
        bool online = (xEventGroupGetBits(egNet) & NET_MQTT_UP) != 0u;
        bool alarm = c_temp || c_rh || c_tilt || (c_last_shock && (now - c_last_shock) < 5000u);
        if (alarm) {
            r = ((now / 250u) % 2u) == 0u;          /* red fast blink */
        } else if (c_door) {
            r = true;                                /* red solid: door open */
        } else if (online) {
            b = (now % 2000u) < 100u;                /* blue heartbeat: all OK, online */
        } else {
            r = (now % 2000u) < 100u;                /* red heartbeat: offline */
        }
        break;
    }
    }
    if (r != board_led_red_is_on()) board_led_red(r);
    if (b != board_led_blue_is_on()) board_led_blue(b);
}

/* ---------------- state snapshot ---------------- */
static void snapshot(output_state_t *o, uint32_t now)
{
    memset(o, 0, sizeof *o);
    o->indicator = s_ind;
    o->blink_ms = s_blink;
    o->led_red = board_led_red_is_on();
    o->led_blue = board_led_blue_is_on();
    o->buzzer = s_buz;
    o->buzzer_on = board_buzzer_is_on();
    o->alarm_armed = s_armed;
    o->owner = s_owner;
    if (s_owner == OWNER_LOCAL && (int32_t)(s_local_until - now) > 0) {
        o->override_s_left = (uint16_t)((s_local_until - now + 999u) / 1000u);
    }
    o->req_indicator = s_req_ind;
    o->req_armed = s_req_armed;
    o->req_source = s_req_src;
    strncpy(o->req_cmd_id, s_req_id, sizeof o->req_cmd_id - 1u);
}

static uint32_t s_sig_last;
static uint32_t state_signature(void)
{
    return (uint32_t)s_ind | ((uint32_t)s_owner << 3) | ((uint32_t)s_armed << 5) |
           ((uint32_t)s_req_ind << 6) | ((uint32_t)s_req_armed << 9) | ((uint32_t)s_req_src << 10) |
           ((uint32_t)s_blink << 16);
}

static void publish_state(uint32_t now, bool force)
{
    output_state_t o;
    snapshot(&o, now);
    xQueueOverwrite(mbOutputState, &o);
    uint32_t sig = state_signature();
    if (force || sig != s_sig_last) {
        s_sig_last = sig;
        out_msg_t m;
        m.kind = OUT_STATUS;
        xQueueSend(qOutbound, &m, 0);   /* CommTask builds the status from the mailbox */
    }
}

/* ---------------- ownership (PRD 7.6) ---------------- */
static void local_take(uint32_t now)
{
    s_owner = OWNER_LOCAL;
    s_local_until = now + LOCAL_HOLD_S * 1000u;
    s_req_src = SRC_LOCAL;
    s_req_id[0] = '\0';
    xTimerReset(s_local_timer, 0);   /* restarts the 60 s hold on every press */
}

static void local_end(const char *why)
{
    if (s_owner != OWNER_LOCAL) return;
    s_owner = OWNER_AUTO;
    s_ind = IND_AUTO;
    s_req_ind = IND_AUTO;
    s_req_src = SRC_AUTO;
    xTimerStop(s_local_timer, 0);
    log_printf("LOCAL override ended (%s) -> AUTO", why);
}

static void local_timer_cb(TimerHandle_t t)
{
    (void)t;
    xTaskNotify(hControlTask, CTL_BIT_LOCAL_END, eSetBits);
}

/* ---------------- events ---------------- */
static void forward_event(uint8_t type, float value, uint32_t tick)
{
    out_msg_t m;
    m.kind = OUT_EVENT;
    m.u.ev.type = type;
    m.u.ev.value = value;
    m.u.ev.tick = tick;
    xQueueSend(qOutbound, &m, 0);
}

static void alarm_raised(uint32_t now)
{
    c_alarm_silenced = false;     /* a new alarm re-enables the sound after an earlier silence */
    c_last_alarm_beep = now;
}

static void handle_event(uint8_t type, float value, uint32_t tick, uint32_t now)
{
    switch (type) {
    case EV_TEMP_HIGH: c_temp = true; alarm_raised(now); if (s_armed) buz_play(BUZ_WARN, PAT_WARN, 3, now); break;
    case EV_TEMP_OK:   c_temp = false; break;
    case EV_RH_HIGH:   c_rh = true; alarm_raised(now); if (s_armed) buz_play(BUZ_WARN, PAT_WARN, 3, now); break;
    case EV_RH_OK:     c_rh = false; break;
    case EV_DOOR_OPEN:
        c_door = true; c_door_since = now; c_last_reminder = 0;
        c_door_silenced = false; c_door_too_long_sent = false;
        break;
    case EV_DOOR_CLOSED: c_door = false; break;
    case EV_SHOCK: c_last_shock = now ? now : 1u; alarm_raised(now); if (s_armed) buz_play(BUZ_ALARM, PAT_ALARM, 5, now); break;
    case EV_TILT:  c_tilt = true; alarm_raised(now); if (s_armed) buz_play(BUZ_ALARM, PAT_ALARM, 5, now); break;
    case EV_TILT_CLEAR: c_tilt = false; break;
    default: break;
    }
    char v[16];
    fmt_fixed(v, sizeof v, value, 2);
    log_printf("event %s value=%s %s", event_name(type), v, event_unit(type));
    forward_event(type, value, tick);
}

static void door_reminder(uint32_t now)
{
    static const uint16_t rem[] = {80, 80, 80};
    if (!c_door || (now - c_door_since) < DOOR_OPEN_TOO_LONG_S * 1000u) return;
    if (!c_door_too_long_sent) {
        c_door_too_long_sent = true;
        handle_event(EV_DOOR_TOO_LONG, (float)((now - c_door_since) / 1000u), now, now);
    }
    if (c_last_reminder == 0u || (now - c_last_reminder) >= DOOR_REMINDER_EVERY_S * 1000u) {
        c_last_reminder = now;
        if (s_armed && !c_door_silenced) buz_play(BUZ_REMINDER, rem, 3, now);
    }
}

/* Tilt and temperature/humidity alarms keep sounding while the condition lasts, until RIGHT
 * or a remote SILENCE. A new alarm event re-enables the sound (alarm_raised). */
static void alarm_repeat(uint32_t now)
{
    if (!s_armed || c_alarm_silenced) return;
    if (c_tilt) {
        if ((now - c_last_alarm_beep) >= ALARM_REPEAT_MS) {
            c_last_alarm_beep = now;
            buz_play(BUZ_ALARM, PAT_ALARM, 5, now);
        }
    } else if (c_temp || c_rh) {
        if ((now - c_last_alarm_beep) >= WARN_REPEAT_MS) {
            c_last_alarm_beep = now;
            buz_play(BUZ_WARN, PAT_WARN, 3, now);
        }
    }
}

/* ---------------- buttons ---------------- */
static uint32_t s_btn_last[4];
static uint32_t s_btn_up_since[4];   /* tick the button was last seen go up; 0 = held down */
static const uint16_t BTN_PINS[4] = {BTN_LEFT_PIN, BTN_RIGHT_PIN, BTN_UP_PIN, BTN_DOWN_PIN};
static bool     s_down_held, s_down_long_done;
static uint32_t s_down_t0;

static bool debounce(int i, uint16_t pin, uint32_t now)
{
    if ((now - s_btn_last[i]) < 200u) return false;
    if (!board_button_pressed(pin)) return false;   /* glitch / bounce */
    /* contact bounce on release also makes falling edges: a real press needs the button
     * to have been up for BTN_RELEASE_MS first */
    if (s_btn_up_since[i] == 0u || (now - s_btn_up_since[i]) < BTN_RELEASE_MS) return false;
    s_btn_last[i] = now;
    return true;
}

static void handle_buttons(uint32_t bits, uint32_t now)
{
    if ((bits & CTL_BIT_BTN_LEFT) && debounce(0, BTN_LEFT_PIN, now)) {
        s_ind = (uint8_t)((s_ind + 1u) % 4u);     /* OFF -> ON -> BLINK -> AUTO -> OFF */
        s_req_ind = s_ind;
        local_take(now);
        click(now);
        log_printf("button LEFT: indicator -> %s (LOCAL)", IND_NAMES[s_ind]);
        forward_event(EV_BUTTON, 1.0f, now);
    }
    if ((bits & CTL_BIT_BTN_RIGHT) && debounce(1, BTN_RIGHT_PIN, now)) {
        buz_stop();
        c_door_silenced = true; c_alarm_silenced = true;
        local_take(now);
        log_printf("button RIGHT: silence (LOCAL)");
        forward_event(EV_BUTTON, 2.0f, now);
    }
    if ((bits & CTL_BIT_BTN_UP) && debounce(2, BTN_UP_PIN, now)) {
        s_armed = !s_armed;
        s_req_armed = s_armed;
        local_take(now);
        click(now);
        log_printf("button UP: alarm %s (LOCAL)", s_armed ? "ARMED" : "DISARMED");
        forward_event(EV_BUTTON, 3.0f, now);
    }
    if ((bits & CTL_BIT_BTN_DOWN) && debounce(3, BTN_DOWN_PIN, now)) {
        s_down_held = true;
        s_down_long_done = false;
        s_down_t0 = now;
    }
    if (s_down_held) {   /* DOWN: short = re-capture tilt rest, long (3 s) = end LOCAL */
        if (board_button_pressed(BTN_DOWN_PIN)) {
            if (!s_down_long_done && (now - s_down_t0) >= DOWN_LONG_MS) {
                static const uint16_t two[] = {40, 80, 40};
                s_down_long_done = true;
                local_end("DOWN long-press");
                buz_play(BUZ_CLICK, two, 3, now);
                forward_event(EV_BUTTON, 5.0f, now);
            }
        } else {
            s_down_held = false;
            if (!s_down_long_done) {
                xTaskNotify(hMotionTask, MOT_BIT_RECAL, eSetBits);
                click(now);
                log_printf("button DOWN: re-capture tilt rest vector");
                forward_event(EV_BUTTON, 4.0f, now);
            }
        }
    }
    for (int i = 0; i < 4; i++) {      /* track how long each button has been up */
        if (board_button_pressed(BTN_PINS[i])) s_btn_up_since[i] = 0u;
        else if (s_btn_up_since[i] == 0u) s_btn_up_since[i] = now ? now : 1u;
    }
}

void control_button_isr(uint16_t pin)
{
    BaseType_t woken = pdFALSE;
    uint32_t bit = 0;
    switch (pin) {
    case BTN_LEFT_PIN:  bit = CTL_BIT_BTN_LEFT; break;
    case BTN_DOWN_PIN:  bit = CTL_BIT_BTN_DOWN; break;
    case BTN_RIGHT_PIN: bit = CTL_BIT_BTN_RIGHT; break;
    case BTN_UP_PIN:    bit = CTL_BIT_BTN_UP; break;
    default: return;
    }
    if (hControlTask != NULL) {
        xTaskNotifyFromISR(hControlTask, bit, eSetBits, &woken);   /* debounce in the task */
        portYIELD_FROM_ISR(woken);
    }
}

/* ---------------- command validation (PRD 7.5) ---------------- */
typedef enum { F_MISSING = 0, F_OK, F_BADTYPE } fres_t;

static fres_t get_field(const char *js, size_t jl, const char *key, const char **val, size_t *vlen, JSONTypes_t *type)
{
    if (JSON_SearchConst(js, jl, key, strlen(key), val, vlen, type) != JSONSuccess) {
        return F_MISSING;
    }
    return F_OK;
}

static fres_t get_str(const char *js, size_t jl, const char *key, char *out, size_t cap)
{
    const char *v;
    size_t n;
    JSONTypes_t t;
    if (get_field(js, jl, key, &v, &n, &t) != F_OK) return F_MISSING;
    if (t != JSONString || n >= cap) return F_BADTYPE;
    memcpy(out, v, n);
    out[n] = '\0';
    return F_OK;
}

static fres_t get_int(const char *js, size_t jl, const char *key, int32_t *out)
{
    const char *v;
    size_t n;
    JSONTypes_t t;
    char tmp[12];
    if (get_field(js, jl, key, &v, &n, &t) != F_OK) return F_MISSING;
    if (t != JSONNumber || n == 0u || n >= sizeof tmp) return F_BADTYPE;
    for (size_t i = 0; i < n; i++) {
        if (!((v[i] >= '0' && v[i] <= '9') || (i == 0u && v[i] == '-'))) return F_BADTYPE;  /* integers only */
    }
    memcpy(tmp, v, n);
    tmp[n] = '\0';
    *out = (int32_t)strtol(tmp, NULL, 10);
    return F_OK;
}

static fres_t get_bool(const char *js, size_t jl, const char *key, bool *out)
{
    const char *v;
    size_t n;
    JSONTypes_t t;
    if (get_field(js, jl, key, &v, &n, &t) != F_OK) return F_MISSING;
    if (t == JSONTrue) { *out = true; return F_OK; }
    if (t == JSONFalse) { *out = false; return F_OK; }
    return F_BADTYPE;
}

static bool cmd_id_ok(const char *id)
{
    size_t n = strlen(id);
    if (n < 1u || n > 32u) return false;
    for (size_t i = 0; i < n; i++) {
        char c = id[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
}

static uint8_t check_keys(const char *js, size_t jl, const char *const *allowed, int nallowed)
{
    size_t start = 0, next = 0;
    JSONPair_t p;
    while (JSON_Iterate(js, jl, &start, &next, &p) == JSONSuccess) {
        bool known = false;
        for (int i = 0; i < nallowed && !known; i++) {
            known = p.key && strlen(allowed[i]) == p.keyLength && memcmp(allowed[i], p.key, p.keyLength) == 0;
        }
        if (!known) return RJ_UNKNOWN_FIELD;
    }
    return RJ_NONE;
}

static int find_enum(const char *s, const char *const *names, int n)
{
    for (int i = 0; i < n; i++) {
        if (strcmp(s, names[i]) == 0) return i;
    }
    return -1;
}

static uint8_t rate_check(uint32_t now)
{
    int in1s = 0, in60s = 0;
    s_arrivals[s_arr_next] = now ? now : 1u;
    s_arr_next = (uint8_t)((s_arr_next + 1u) % 30u);
    for (int i = 0; i < 30; i++) {
        if (s_arrivals[i] == 0u) continue;
        uint32_t age = now - s_arrivals[i];
        if (age < 1000u) in1s++;
        if (age < 60000u) in60s++;
    }
    return (in1s > 5 || in60s > 30) ? RJ_RATE_LIMITED : RJ_NONE;
}

static bool seen_before(const char *id)
{
    for (int i = 0; i < 16; i++) {
        if (strcmp(s_seen_ids[i], id) == 0) return true;
    }
    strncpy(s_seen_ids[s_seen_next], id, 32);
    s_seen_ids[s_seen_next][32] = '\0';
    s_seen_next = (uint8_t)((s_seen_next + 1u) % 16u);
    return false;
}

static void handle_cmd(const control_in_t *m, uint32_t t_deq)
{
    static const char *const K_IND[] = {"v", "cmd_id", "device_id", "mode", "blink_ms"};
    static const char *const K_BUZ[] = {"v", "cmd_id", "device_id", "action", "duration_ms"};
    static const char *const K_ALM[] = {"v", "cmd_id", "device_id", "armed"};
    static const char *const ACTIONS[] = {"BEEP", "SILENCE", "LOCATE"};
    out_msg_t o;
    const char *js = m->u.cmd.json;
    size_t jl = strlen(js);
    uint8_t r = RJ_NONE;
    uint8_t rate = rate_check(t_deq);
    char devid[40];
    char sval[12];
    int32_t iv = 0, v = 0;
    bool bv = false;
    int mode = -1, action = -1;
    int32_t blink = -1, dur = -1;
    fres_t f;

    memset(&o, 0, sizeof o);
    o.kind = OUT_ACK;
    o.u.ack.command = m->u.cmd.topic;
    strcpy(o.u.ack.requested, "null");

    /* 1-2: transport checks */
    if (m->u.cmd.len > CMD_MAX_JSON) r = RJ_PAYLOAD_TOO_LARGE;
    else if (m->u.cmd.retained) r = RJ_RETAINED;
    /* 3: JSON object */
    else if (jl == 0u || js[0] != '{' || JSON_Validate(js, jl) != JSONSuccess) r = RJ_MALFORMED_JSON;

    if (r == RJ_NONE || r == RJ_RETAINED) {   /* try to recover cmd_id for the ack */
        if (JSON_Validate(js, jl) == JSONSuccess &&
            get_str(js, jl, "cmd_id", o.u.ack.cmd_id, sizeof o.u.ack.cmd_id) == F_OK &&
            cmd_id_ok(o.u.ack.cmd_id)) {
            o.u.ack.has_id = true;
        }
    }
    /* 4: envelope */
    if (r == RJ_NONE) {
        f = get_int(js, jl, "v", &v);
        if (f == F_MISSING) r = RJ_MISSING_FIELD;
        else if (f == F_BADTYPE || v != 1) r = RJ_BAD_VERSION;
        else if (!o.u.ack.has_id) {
            r = (get_field(js, jl, "cmd_id", &(const char *){0}, &(size_t){0}, &(JSONTypes_t){0}) == F_MISSING)
                    ? RJ_MISSING_FIELD : RJ_BAD_TYPE;
        }
    }
    if (r == RJ_NONE && m->u.cmd.topic == CMD_UNKNOWN) r = RJ_UNKNOWN_COMMAND;
    /* 5: device id */
    if (r == RJ_NONE) {
        f = get_str(js, jl, "device_id", devid, sizeof devid);
        if (f == F_MISSING) r = RJ_MISSING_FIELD;
        else if (f == F_BADTYPE) r = RJ_BAD_TYPE;
        else if (strcmp(devid, APP_DEVICE_ID) != 0) r = RJ_WRONG_DEVICE;
    }
    /* 6-7: per-command fields, types, no unknown keys, enums, ranges */
    if (r == RJ_NONE) {
        switch (m->u.cmd.topic) {
        case CMD_INDICATOR:
            r = check_keys(js, jl, K_IND, 5);
            if (r) break;
            f = get_str(js, jl, "mode", sval, sizeof sval);
            if (f == F_MISSING) { r = RJ_MISSING_FIELD; break; }
            if (f == F_BADTYPE) { r = RJ_BAD_TYPE; break; }
            mode = find_enum(sval, IND_NAMES, 4);
            if (mode < 0) { r = RJ_UNKNOWN_VALUE; break; }
            f = get_int(js, jl, "blink_ms", &iv);
            if (f == F_BADTYPE) { r = RJ_BAD_TYPE; break; }
            if (f == F_OK) {
                if (mode != IND_BLINK) { r = RJ_UNKNOWN_FIELD; break; }
                if (iv < 100 || iv > 2000) { r = RJ_OUT_OF_RANGE; break; }
                blink = iv;
            }
            if (blink > 0) snprintf(o.u.ack.requested, sizeof o.u.ack.requested, "{\"mode\":\"%s\",\"blink_ms\":%ld}", IND_NAMES[mode], (long)blink);
            else snprintf(o.u.ack.requested, sizeof o.u.ack.requested, "{\"mode\":\"%s\"}", IND_NAMES[mode]);
            break;
        case CMD_BUZZER:
            r = check_keys(js, jl, K_BUZ, 5);
            if (r) break;
            f = get_str(js, jl, "action", sval, sizeof sval);
            if (f == F_MISSING) { r = RJ_MISSING_FIELD; break; }
            if (f == F_BADTYPE) { r = RJ_BAD_TYPE; break; }
            action = find_enum(sval, ACTIONS, 3);
            if (action < 0) { r = RJ_UNKNOWN_VALUE; break; }
            f = get_int(js, jl, "duration_ms", &iv);
            if (f == F_BADTYPE) { r = RJ_BAD_TYPE; break; }
            if (action == 0) {
                if (f == F_MISSING) { r = RJ_MISSING_FIELD; break; }
                if (iv < 50 || iv > 2000) { r = RJ_OUT_OF_RANGE; break; }
                dur = iv;
                snprintf(o.u.ack.requested, sizeof o.u.ack.requested, "{\"action\":\"BEEP\",\"duration_ms\":%ld}", (long)dur);
            } else {
                if (f == F_OK) { r = RJ_UNKNOWN_FIELD; break; }
                snprintf(o.u.ack.requested, sizeof o.u.ack.requested, "{\"action\":\"%s\"}", ACTIONS[action]);
            }
            break;
        case CMD_ALARM:
            r = check_keys(js, jl, K_ALM, 4);
            if (r) break;
            f = get_bool(js, jl, "armed", &bv);
            if (f == F_MISSING) { r = RJ_MISSING_FIELD; break; }
            if (f == F_BADTYPE) { r = RJ_BAD_TYPE; break; }
            snprintf(o.u.ack.requested, sizeof o.u.ack.requested, "{\"armed\":%s}", bv ? "true" : "false");
            break;
        default:
            r = RJ_UNKNOWN_COMMAND;
            break;
        }
    }
    /* 8: duplicate id, 9: rate, 10: priority rule */
    if (r == RJ_NONE && seen_before(o.u.ack.cmd_id)) r = RJ_DUPLICATE_ID;
    if (r == RJ_NONE && rate != RJ_NONE) r = rate;
    if (r == RJ_NONE && s_owner == OWNER_LOCAL) {
        bool raises = (m->u.cmd.topic == CMD_INDICATOR && mode != IND_OFF) ||
                      (m->u.cmd.topic == CMD_BUZZER && action != 1) ||
                      (m->u.cmd.topic == CMD_ALARM && bv);
        if (raises) r = RJ_LOCAL_OVERRIDE;   /* OFF / SILENCE / disarm are always allowed */
    }

    uint32_t now = (uint32_t)xTaskGetTickCount();
    if (r == RJ_NONE) {
        bool keep_local = (s_owner == OWNER_LOCAL);
        switch (m->u.cmd.topic) {
        case CMD_INDICATOR:
            s_ind = (uint8_t)mode;
            if (mode == IND_BLINK) s_blink = (uint16_t)(blink > 0 ? blink : 500);
            s_req_ind = (uint8_t)mode;
            if (!keep_local) s_owner = (mode == IND_AUTO) ? OWNER_AUTO : OWNER_REMOTE;
            break;
        case CMD_BUZZER:
            if (action == 0) {
                uint16_t p[1] = {(uint16_t)dur};
                buz_stop();
                buz_play(BUZ_BEEP, p, 1, now);
            } else if (action == 2) {
                static const uint16_t loc[] = {100, 100, 100, 100, 100};
                buz_stop();
                buz_play(BUZ_LOCATE, loc, 5, now);
            } else {
                buz_stop();
                c_door_silenced = true; c_alarm_silenced = true;
            }
            if (!keep_local && action != 1) s_owner = OWNER_REMOTE;
            break;
        case CMD_ALARM:
            s_armed = bv;
            s_req_armed = bv;
            if (!keep_local) s_owner = OWNER_REMOTE;
            break;
        default:
            break;
        }
        s_req_src = SRC_REMOTE;
        strncpy(s_req_id, o.u.ack.cmd_id, sizeof s_req_id - 1u);
        led_update(now);   /* apply now so the read-back reflects the new state */
        o.u.ack.accepted = true;
    }
    o.u.ack.reason = r;
    o.u.ack.apply_ms = (uint16_t)((uint32_t)xTaskGetTickCount() - t_deq);
    o.u.ack.tick = (uint32_t)xTaskGetTickCount();
    snapshot(&o.u.ack.actual, o.u.ack.tick);   /* actual = read back from GPIO ODR */

    log_printf("cmd %s id=%s -> %s%s%s", m->u.cmd.topic == CMD_INDICATOR ? "indicator" :
               m->u.cmd.topic == CMD_BUZZER ? "buzzer" : m->u.cmd.topic == CMD_ALARM ? "alarm" : "unknown",
               o.u.ack.has_id ? o.u.ack.cmd_id : "null", r ? "REJECTED " : "accepted",
               r ? reject_name(r) : "", "");
    if (xQueueSend(qOutbound, &o, pdMS_TO_TICKS(5)) != pdPASS) {
        log_printf("qOutbound full: ack dropped");
    }
}

/* ---------------- task ---------------- */
void ControlTask(void *arg)
{
    (void)arg;
    s_local_timer = xTimerCreate("local", pdMS_TO_TICKS(LOCAL_HOLD_S * 1000u), pdFALSE, NULL, local_timer_cb);
    configASSERT(s_local_timer);

    uint32_t now = (uint32_t)xTaskGetTickCount();
    publish_state(now, true);
    log_printf("ControlTask ready: indicator AUTO, alarm ARMED, buzzer OFF");
    uint32_t last_mb = now;

    for (;;) {
        uint32_t bits = 0;
        xTaskNotifyWait(0, 0xFFFFFFFFu, &bits, pdMS_TO_TICKS(10));
        now = (uint32_t)xTaskGetTickCount();
        app_alive(ALIVE_CONTROL);

        handle_buttons(bits, now);
        if ((bits & CTL_BIT_LOCAL_END) && s_owner == OWNER_LOCAL) {
            local_end("60 s without button activity");
        }
        while (xQueueReceive(qControlIn, &s_in, 0) == pdTRUE) {
            if (s_in.kind == CIN_CMD) {
                handle_cmd(&s_in, (uint32_t)xTaskGetTickCount());
            } else {
                handle_event(s_in.u.ev.type, s_in.u.ev.value, s_in.u.ev.tick, now);
            }
        }
        door_reminder(now);
        alarm_repeat(now);
        buz_update(now);
        led_update(now);

        bool changed = state_signature() != s_sig_last;
        if (changed || (now - last_mb) >= 500u) {
            last_mb = now;
            publish_state(now, false);
        }
    }
}

/* names for CommTask JSON */
const char *ind_name(uint8_t m) { return m < 4u ? IND_NAMES[m] : "?"; }
const char *buz_name(uint8_t b) { return b < 7u ? BUZ_NAMES[b] : "?"; }
