/*
 * comm_task.c - CommTask (P2): coreMQTT client over the serial link.
 *
 * State machine (PRD 5.8, with LINK_OPEN in place of WIFI_JOIN):
 *   LINK_OPEN -> MQTT_CONNECT -> ONLINE -> (error) -> BACKOFF 1,2,4,..30 s -> LINK_OPEN
 * Publishes telemetry / event / status (retained, + LWT) / ack; subscribes to
 * cmd/+ (QoS 1) and time (QoS 0). Sensing never waits for this task: producers
 * use zero-timeout queue sends, and this task runs below them in priority.
 */
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "core_json.h"
#include "core_mqtt.h"
#include "link.h"
#include "uart_io.h"
#include "util.h"

#if __has_include("secrets.h")
#include "secrets.h"
#else
#error "firmware/include/secrets.h is missing: copy secrets.example.h to secrets.h and fill it in (see README)"
#endif

const char *ind_name(uint8_t m);
const char *buz_name(uint8_t b);

#define T_TELEMETRY TOPIC_ROOT "/telemetry"
#define T_EVENT     TOPIC_ROOT "/event"
#define T_STATUS    TOPIC_ROOT "/status"
#define T_ACK       TOPIC_ROOT "/ack"
#define T_CMD_ALL   TOPIC_ROOT "/cmd/+"
#define T_CMD_PFX   TOPIC_ROOT "/cmd/"
#define T_TIME      TOPIC_ROOT "/time"

static MQTTContext_t s_mqtt;
static NetworkContext_t s_net;
static uint8_t s_netbuf[1536];
static MQTTPubAckInfo_t s_out_rec[16];
static MQTTPubAckInfo_t s_in_rec[8];
static char s_json[1024];
static control_in_t s_cin;
static telemetry_rec_t s_rec;
static out_msg_t s_out;
static uint32_t s_event_seq;
static uint32_t s_pub_ok, s_pub_fail, s_reconnects;
static bool s_first_connect = true;
static bool s_busy;   /* last publish failed only because the in-flight window is full */
static uint16_t s_last_pid;   /* packet id of the last successful publish() */

/* Telemetry and events are kept until their PUBACK. The session is clean, so the broker
 * resends nothing: when the link drops, unacknowledged records go back to the front of their
 * queues and are published again after reconnect. Found in test F-03 (2026-12-14): with the
 * bridge killed, the board needs ~30 s (keep-alive) to notice, and the 7 records sent in that
 * time were lost. A record whose PUBACK was lost can arrive twice; it carries the same device
 * timestamp, so InfluxDB overwrites the same point. */
#define INFLIGHT_MAX 8
typedef struct {
    uint16_t pid;                 /* 0 = free slot */
    uint8_t  kind;                /* 1 = telemetry, 2 = event */
    uint32_t order;               /* publish order, for requeueing oldest-first */
    union { telemetry_rec_t tel; out_msg_t out; } u;
} inflight_t;
static inflight_t s_inflight[INFLIGHT_MAX];
static uint32_t s_inflight_order;

static const char LWT_JSON[] =
    "{\"v\":1,\"device_id\":\"" APP_DEVICE_ID "\",\"online\":false,\"reason\":\"lwt\"}";

/* ------------------------------------------------------------------ */
static uint32_t get_time_ms(void) { return (uint32_t)xTaskGetTickCount(); }

static void add_time(jw_t *w, uint32_t tick)
{
    uint64_t ms;
    bool valid = time_tick_to_epoch(tick, &ms);
    if (valid) jw_u64(w, "timestamp", ms);
    else jw_null(w, "timestamp");
    jw_bool(w, "time_valid", valid);
}

static void add_header(jw_t *w)
{
    jw_init(w, s_json, sizeof s_json);
    jw_obj_begin(w, NULL);
    jw_int(w, "v", 1);
    jw_str(w, "device_id", APP_DEVICE_ID);
    jw_uint(w, "boot_id", g_boot_id);
}

static void add_state(jw_t *w, const char *key, const output_state_t *o)
{
    static const char *const OWN[] = {"AUTO", "REMOTE", "LOCAL"};
    jw_obj_begin(w, key);
    jw_str(w, "indicator", ind_name(o->indicator));
    if (o->indicator == IND_BLINK) jw_uint(w, "blink_ms", o->blink_ms);
    jw_bool(w, "led_red", o->led_red);
    jw_bool(w, "led_blue", o->led_blue);
    jw_str(w, "buzzer", buz_name(o->buzzer));
    jw_bool(w, "buzzer_on", o->buzzer_on);
    jw_bool(w, "alarm_armed", o->alarm_armed);
    jw_str(w, "owner", o->owner < 3u ? OWN[o->owner] : "?");
    jw_uint(w, "override_s_left", o->override_s_left);
    jw_obj_end(w);
}

static bool publish(const char *topic, const char *payload, bool retain)
{
    MQTTPublishInfo_t p;
    memset(&p, 0, sizeof p);
    p.qos = MQTTQoS1;
    p.retain = retain;
    p.pTopicName = topic;
    p.topicNameLength = (uint16_t)strlen(topic);
    p.pPayload = payload;
    p.payloadLength = strlen(payload);
    uint16_t pid = MQTT_GetPacketId(&s_mqtt);
    MQTTStatus_t st = MQTT_Publish(&s_mqtt, &p, pid);
    if (st == MQTTSuccess) {
        s_pub_ok++;
        s_last_pid = pid;
        return true;
    }
    if (st == MQTTNoMemory) {
        s_busy = true;   /* all QoS 1 slots wait for PUBACK: keep the item, retry later */
        return false;
    }
    s_pub_fail++;
    log_printf("publish %s failed: %s", topic, MQTT_Status_strerror(st));
    return false;
}

/* ------------------------------------------------------------------ */
static bool publish_status(const char *reason)
{
    static const char *const SRC[] = {"auto", "remote", "local"};
    output_state_t o;
    jw_t w;
    uint32_t now = (uint32_t)xTaskGetTickCount();
    if (xQueuePeek(mbOutputState, &o, 0) != pdTRUE) {
        memset(&o, 0, sizeof o);
    }
    add_header(&w);
    jw_bool(&w, "online", true);
    jw_str(&w, "reason", reason);
    jw_str(&w, "fw", FW_VERSION);
    jw_uint(&w, "uptime_s", now / 1000u);
    jw_str(&w, "reset_cause", g_reset_cause);
    add_time(&w, now);
    jw_obj_begin(&w, "requested");
    jw_str(&w, "indicator", ind_name(o.req_indicator));
    jw_bool(&w, "alarm_armed", o.req_armed);
    jw_str(&w, "source", o.req_source < 3u ? SRC[o.req_source] : "?");
    if (o.req_cmd_id[0]) jw_str(&w, "cmd_id", o.req_cmd_id);
    else jw_null(&w, "cmd_id");
    jw_obj_end(&w);
    add_state(&w, "actual", &o);
    jw_uint(&w, "fault_bits", fault_get());
    jw_uint(&w, "heap_free", (uint32_t)xPortGetFreeHeapSize());
    jw_uint(&w, "heap_min", (uint32_t)xPortGetMinimumEverFreeHeapSize());
    jw_uint(&w, "reconnects", s_reconnects);
    jw_obj_end(&w);
    if (!jw_done(&w)) return false;
    return publish(T_STATUS, s_json, true);
}

static bool publish_telemetry(const telemetry_rec_t *r)
{
    jw_t w;
    add_header(&w);
    jw_uint(&w, "seq", r->seq);
    if (r->time_valid) jw_u64(&w, "timestamp", r->epoch_ms);
    else jw_null(&w, "timestamp");
    jw_bool(&w, "time_valid", r->time_valid);
    jw_uint(&w, "uptime_ms", r->uptime_ms);
    jw_uint(&w, "window_ms", SENSOR_PERIOD_MS * TELEMETRY_EVERY_N);
    if (r->env_ok) {
        jw_float(&w, "temperature_c", r->temp_c, 2);
        jw_float(&w, "humidity_pct", r->rh_pct, 1);
    } else {
        jw_null(&w, "temperature_c");
        jw_null(&w, "humidity_pct");
    }
    if (r->lux_ok) jw_float(&w, "light_lux", r->lux, 1);
    else jw_null(&w, "light_lux");
    if (r->prox_ok) {
        jw_uint(&w, "proximity", r->prox);
        jw_uint(&w, "proximity_max", r->prox_max);
    } else {
        jw_null(&w, "proximity");
        jw_null(&w, "proximity_max");
    }
    if (r->motion_ok) {
        jw_obj_begin(&w, "accel_g");
        jw_float(&w, "x", r->accel_g.x, 3);
        jw_float(&w, "y", r->accel_g.y, 3);
        jw_float(&w, "z", r->accel_g.z, 3);
        jw_obj_end(&w);
        jw_obj_begin(&w, "gyro_dps");
        jw_float(&w, "x", r->gyro_dps.x, 2);
        jw_float(&w, "y", r->gyro_dps.y, 2);
        jw_float(&w, "z", r->gyro_dps.z, 2);
        jw_obj_end(&w);
        jw_float(&w, "vib_rms_g", r->vib_rms_g, 4);
        jw_float(&w, "peak_g", r->peak_g, 3);
        jw_float(&w, "tilt_deg", r->tilt_deg, 1);
    } else {
        jw_null(&w, "accel_g");
        jw_null(&w, "gyro_dps");
        jw_null(&w, "vib_rms_g");
        jw_null(&w, "peak_g");
        jw_null(&w, "tilt_deg");
    }
    jw_bool(&w, "door_open", r->door_open);
    jw_uint(&w, "shock_count", r->shock_count);
    jw_obj_begin(&w, "sensor_ok");
    jw_bool(&w, "aht10", r->ok_aht);
    jw_bool(&w, "ap3216c", r->ok_ap);
    jw_bool(&w, "icm20608", r->ok_icm);
    jw_obj_end(&w);
    jw_uint(&w, "dropped", r->dropped);
    jw_obj_end(&w);
    if (!jw_done(&w)) return false;
    return publish(T_TELEMETRY, s_json, false);
}

static bool publish_out(const out_msg_t *m)
{
    jw_t w;
    static const char *const CMD[] = {"indicator", "buzzer", "alarm", "unknown"};
    if (m->kind == OUT_STATUS) {
        return publish_status("change");
    }
    add_header(&w);
    if (m->kind == OUT_EVENT) {
        jw_str(&w, "type", event_name(m->u.ev.type));
        jw_float(&w, "value", m->u.ev.value, 3);
        jw_str(&w, "unit", event_unit(m->u.ev.type));
        jw_uint(&w, "seq", ++s_event_seq);
        jw_uint(&w, "uptime_ms", m->u.ev.tick);
        add_time(&w, m->u.ev.tick);
        jw_obj_end(&w);
        return jw_done(&w) && publish(T_EVENT, s_json, false);
    }
    /* OUT_ACK */
    if (m->u.ack.has_id) jw_str(&w, "cmd_id", m->u.ack.cmd_id);
    else jw_null(&w, "cmd_id");
    jw_str(&w, "command", CMD[m->u.ack.command < 4u ? m->u.ack.command : 3u]);
    jw_str(&w, "result", m->u.ack.accepted ? "accepted" : "rejected");
    if (m->u.ack.accepted) jw_null(&w, "reason");
    else jw_str(&w, "reason", reject_name(m->u.ack.reason));
    jw_raw(&w, "requested", m->u.ack.requested);
    add_state(&w, "actual", &m->u.ack.actual);
    jw_uint(&w, "apply_ms", m->u.ack.apply_ms);
    add_time(&w, m->u.ack.tick);
    jw_obj_end(&w);
    return jw_done(&w) && publish(T_ACK, s_json, false);
}

/* ------------------------------------------------------------------ */
static uint64_t parse_u64(const char *s, size_t n, bool *ok)
{
    uint64_t v = 0;
    *ok = n > 0u && n < 20u;
    for (size_t i = 0; *ok && i < n; i++) {
        if (s[i] < '0' || s[i] > '9') *ok = false;
        else v = v * 10u + (uint64_t)(s[i] - '0');
    }
    return v;
}

static void on_publish(const MQTTPublishInfo_t *p)
{
    size_t tl = p->topicNameLength;
    const char *t = p->pTopicName;

    if (tl == strlen(T_TIME) && memcmp(t, T_TIME, tl) == 0) {
        const char *v;
        size_t vl;
        JSONTypes_t ty;
        bool ok = false;
        if (JSON_Validate(p->pPayload, p->payloadLength) == JSONSuccess &&
            JSON_SearchConst(p->pPayload, p->payloadLength, "epoch_ms", 8, &v, &vl, &ty) == JSONSuccess &&
            ty == JSONNumber) {
            uint64_t ms = parse_u64(v, vl, &ok);
            if (ok && ms > 1600000000000ull) {           /* sanity: after Sep 2020 */
                bool first = !time_is_valid();
                time_set_epoch_ms(ms);
                xEventGroupSetBits(egNet, NET_TIME_OK);
                if (first) log_printf("time synced from %s", T_TIME);
            }
        }
        return;
    }
    if (tl > strlen(T_CMD_PFX) && memcmp(t, T_CMD_PFX, strlen(T_CMD_PFX)) == 0) {
        const char *sfx = t + strlen(T_CMD_PFX);
        size_t sl = tl - strlen(T_CMD_PFX);
        memset(&s_cin, 0, sizeof s_cin);
        s_cin.kind = CIN_CMD;
        s_cin.u.cmd.topic = (sl == 9u && memcmp(sfx, "indicator", 9) == 0) ? CMD_INDICATOR :
                            (sl == 6u && memcmp(sfx, "buzzer", 6) == 0)    ? CMD_BUZZER :
                            (sl == 5u && memcmp(sfx, "alarm", 5) == 0)     ? CMD_ALARM : CMD_UNKNOWN;
        s_cin.u.cmd.retained = p->retain;
        s_cin.u.cmd.len = (uint16_t)(p->payloadLength > 0xFFFFu ? 0xFFFFu : p->payloadLength);
        s_cin.u.cmd.rx_tick = (uint32_t)xTaskGetTickCount();
        size_t k = p->payloadLength > CMD_MAX_JSON ? CMD_MAX_JSON : p->payloadLength;
        memcpy(s_cin.u.cmd.json, p->pPayload, k);
        s_cin.u.cmd.json[k] = '\0';
        if (xQueueSend(qControlIn, &s_cin, pdMS_TO_TICKS(20)) == pdPASS) {
            xTaskNotify(hControlTask, CTL_BIT_QUEUE, eSetBits);
        } else {
            fault_set(FAULT_CTLQ_FULL);
            log_printf("qControlIn full: command dropped");
        }
    }
}

/* ------------------------------------------------------------------ */
static inflight_t *inflight_free_slot(void)
{
    for (int i = 0; i < INFLIGHT_MAX; i++) {
        if (s_inflight[i].pid == 0u) return &s_inflight[i];
    }
    return NULL;   /* all slots wait for PUBACK */
}

static void inflight_keep(inflight_t *slot, uint8_t kind, const telemetry_rec_t *tel, const out_msg_t *out)
{
    slot->kind = kind;
    slot->order = ++s_inflight_order;
    if (tel != NULL) slot->u.tel = *tel;
    if (out != NULL) slot->u.out = *out;
    slot->pid = s_last_pid;
}

static void inflight_requeue(void)
{
    unsigned n = 0;
    for (;;) {   /* newest first to the front, so the oldest ends up first */
        inflight_t *pick = NULL;
        for (int i = 0; i < INFLIGHT_MAX; i++) {
            if (s_inflight[i].pid != 0u && (pick == NULL || s_inflight[i].order > pick->order)) {
                pick = &s_inflight[i];
            }
        }
        if (pick == NULL) break;
        BaseType_t ok = (pick->kind == 1u) ? xQueueSendToFront(qTelemetry, &pick->u.tel, 0)
                                          : xQueueSendToFront(qOutbound, &pick->u.out, 0);
        if (ok != pdPASS && pick->kind == 1u) fault_set(FAULT_TEL_DROP);
        pick->pid = 0u;
        n++;
    }
    if (n > 0u) log_printf("requeued %u unacknowledged message(s) for resend", n);
}

static void mqtt_event_cb(MQTTContext_t *ctx, MQTTPacketInfo_t *pkt, MQTTDeserializedInfo_t *di)
{
    (void)ctx;
    if ((pkt->type & 0xF0u) == MQTT_PACKET_TYPE_PUBLISH && di->pPublishInfo != NULL) {
        on_publish(di->pPublishInfo);
    } else if (pkt->type == MQTT_PACKET_TYPE_PUBACK) {
        for (int i = 0; i < INFLIGHT_MAX; i++) {
            if (s_inflight[i].pid != 0u && s_inflight[i].pid == di->packetIdentifier) s_inflight[i].pid = 0u;
        }
    } else if (pkt->type == MQTT_PACKET_TYPE_SUBACK) {
        log_printf("SUBACK id=%u", di->packetIdentifier);
    }
}

/* ------------------------------------------------------------------ */
static bool mqtt_session_start(void)
{
    TransportInterface_t tr;
    MQTTFixedBuffer_t fb = {s_netbuf, sizeof s_netbuf};
    MQTTConnectInfo_t ci;
    MQTTPublishInfo_t will;
    MQTTSubscribeInfo_t subs[2];
    bool session_present = false;
    MQTTStatus_t st;

    memset(&tr, 0, sizeof tr);
    tr.pNetworkContext = &s_net;
    tr.send = link_send;
    tr.recv = link_recv;
    tr.writev = NULL;

    st = MQTT_Init(&s_mqtt, &tr, get_time_ms, mqtt_event_cb, &fb);
    if (st == MQTTSuccess) {
        st = MQTT_InitStatefulQoS(&s_mqtt, s_out_rec, 16, s_in_rec, 8);
    }
    if (st != MQTTSuccess) {
        log_printf("MQTT_Init failed: %s", MQTT_Status_strerror(st));
        return false;
    }

    memset(&ci, 0, sizeof ci);
    ci.cleanSession = true;
    ci.keepAliveSeconds = MQTT_KEEPALIVE_S;
    ci.pClientIdentifier = APP_DEVICE_ID;
    ci.clientIdentifierLength = (uint16_t)strlen(APP_DEVICE_ID);
    ci.pUserName = MQTT_DEVICE_USER;
    ci.userNameLength = (uint16_t)strlen(MQTT_DEVICE_USER);
    ci.pPassword = MQTT_DEVICE_PASS;
    ci.passwordLength = (uint16_t)strlen(MQTT_DEVICE_PASS);

    memset(&will, 0, sizeof will);
    will.qos = MQTTQoS1;
    will.retain = true;
    will.pTopicName = T_STATUS;
    will.topicNameLength = (uint16_t)strlen(T_STATUS);
    will.pPayload = LWT_JSON;
    will.payloadLength = strlen(LWT_JSON);

    st = MQTT_Connect(&s_mqtt, &ci, &will, 5000, &session_present);
    if (st != MQTTSuccess) {
        log_printf("MQTT CONNECT failed: %s", MQTT_Status_strerror(st));
        return false;
    }

    memset(subs, 0, sizeof subs);
    subs[0].qos = MQTTQoS1;
    subs[0].pTopicFilter = T_CMD_ALL;
    subs[0].topicFilterLength = (uint16_t)strlen(T_CMD_ALL);
    subs[1].qos = MQTTQoS0;
    subs[1].pTopicFilter = T_TIME;
    subs[1].topicFilterLength = (uint16_t)strlen(T_TIME);
    st = MQTT_Subscribe(&s_mqtt, subs, 2, MQTT_GetPacketId(&s_mqtt));
    if (st != MQTTSuccess) {
        log_printf("SUBSCRIBE failed: %s", MQTT_Status_strerror(st));
        return false;
    }
    log_printf("MQTT connected as %s, subscribed %s and %s", APP_DEVICE_ID, T_CMD_ALL, T_TIME);
    return true;
}

/* Wait `ms` in small steps so the heartbeat keeps going. */
static void wait_alive(uint32_t ms)
{
    while (ms > 0u) {
        uint32_t step = ms > 500u ? 500u : ms;
        vTaskDelay(pdMS_TO_TICKS(step));
        app_alive(ALIVE_COMM);
        ms -= step;
    }
}

void CommTask(void *arg)
{
    (void)arg;
    static const uint16_t BACKOFF_S[] = {1, 2, 4, 8, 16, 30};
    uint8_t fails = 0;

    uart_rx_flush();
    for (;;) {
        app_alive(ALIVE_COMM);

        /* ---- LINK_OPEN ---- */
        if (!link_open(3000)) {
            log_printf("link: no answer from bridge/broker (is serial_link.py running?)");
            goto backoff;
        }
        xEventGroupSetBits(egNet, NET_LINK_UP);
        app_alive(ALIVE_COMM);

        /* ---- MQTT_CONNECT ---- */
        if (!mqtt_session_start()) {
            link_close();
            goto backoff;
        }
        xEventGroupSetBits(egNet, NET_MQTT_UP);
        if (!publish_status(s_first_connect ? "boot" : "reconnect")) {
            goto drop;
        }
        s_first_connect = false;
        fails = 0;

        /* ---- ONLINE ---- */
        {
            uint32_t last_tel = 0, last_hb = (uint32_t)xTaskGetTickCount();
            for (;;) {
                uint32_t now = (uint32_t)xTaskGetTickCount();
                app_alive(ALIVE_COMM);

                MQTTStatus_t st = MQTT_ProcessLoop(&s_mqtt);
                if (st != MQTTSuccess && st != MQTTNeedMoreBytes) {
                    log_printf("MQTT loop error: %s", MQTT_Status_strerror(st));
                    break;
                }
                if (!link_is_up()) {
                    log_printf("link down (bridge reported broker connection lost)");
                    break;
                }
                /* acks / events / status from ControlTask */
                s_busy = false;
                inflight_t *slot = NULL;
                if (xQueuePeek(qOutbound, &s_out, 0) == pdTRUE &&
                    (s_out.kind != OUT_EVENT || (slot = inflight_free_slot()) != NULL)) {
                    if (publish_out(&s_out)) {
                        if (s_out.kind == OUT_EVENT) inflight_keep(slot, 2u, NULL, &s_out);
                        xQueueReceive(qOutbound, &s_out, 0);
                    } else if (!s_busy) {
                        break;
                    }
                }
                /* telemetry, rate-limited so a backlog drains at <= 5 msg/s */
                if (!s_busy && (now - last_tel) >= TELEMETRY_MIN_GAP_MS &&
                    (slot = inflight_free_slot()) != NULL &&
                    xQueuePeek(qTelemetry, &s_rec, 0) == pdTRUE) {
                    if (publish_telemetry(&s_rec)) {
                        inflight_keep(slot, 1u, &s_rec, NULL);
                        xQueueReceive(qTelemetry, &s_rec, 0);
                        last_tel = now;
                    } else if (!s_busy) {
                        break;
                    }
                }
                if (!s_busy && (now - last_hb) >= STATUS_HEARTBEAT_S * 1000u) {
                    if (publish_status("heartbeat")) last_hb = now;
                    else if (!s_busy) break;
                }
            }
        }
    drop:
        xEventGroupClearBits(egNet, NET_MQTT_UP | NET_LINK_UP);
        inflight_requeue();
        link_close();
        s_reconnects++;
    backoff:
        xEventGroupClearBits(egNet, NET_MQTT_UP | NET_LINK_UP);
        {
            uint16_t s = BACKOFF_S[fails < 5u ? fails : 5u];
            uint32_t jitter = (g_boot_id ^ (uint32_t)xTaskGetTickCount()) % 500u;
            if (fails < 255u) fails++;
            log_printf("offline: retry in %u s (published ok=%lu fail=%lu, telemetry queued=%u)", s,
                       (unsigned long)s_pub_ok, (unsigned long)s_pub_fail,
                       (unsigned)uxQueueMessagesWaiting(qTelemetry));
            wait_alive(s * 1000u + jitter);
        }
    }
}
