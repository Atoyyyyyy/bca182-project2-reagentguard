#!/usr/bin/env python3
"""ReagentGuard ingestion service: MQTT bca182/<GROUP_ID>/# -> InfluxDB 2.x.

PRD 8.2-8.4:
  * validates every payload (invalid -> dead-letter file, rx_invalid++)
  * assigns the point time: device timestamp if time_valid and plausible
    (<= 5 s ahead, <= 10 min behind the receive time), else receive time;
    the choice is stored in tag ts_source and skew_ms
  * maps telemetry/event/status/ack to measurements env, light, motion, device,
    event, connectivity, control_state, command
  * persistent MQTT session (QoS 1) so the broker queues data while we are down
  * InfluxDB outage: points stay in a bounded buffer and are retried with backoff
  * publishes {"epoch_ms": ...} on bca182/<GROUP_ID>/time every 30 s (and right
    after the board comes online) so the board can timestamp its data
Start:  docker compose up -d   (service "ingest"), or  python ingest.py  with env vars.
"""
import json
import logging
import os
import signal
import sys
import threading
import time
from pathlib import Path

import paho.mqtt.client as mqtt
from influxdb_client import InfluxDBClient, Point, WritePrecision
from influxdb_client.client.write_api import SYNCHRONOUS

GROUP = os.environ.get("GROUP_ID", "reagentguard")
ROOT = f"bca182/{GROUP}"
MQTT_HOST = os.environ.get("MQTT_HOST", "127.0.0.1")
MQTT_PORT = int(os.environ.get("MQTT_PORT", "1883"))
MQTT_USER = os.environ.get("MQTT_USER", "")
MQTT_PASS = os.environ.get("MQTT_PASS", "")
INFLUX_URL = os.environ.get("INFLUX_URL", "http://127.0.0.1:8086")
INFLUX_ORG = os.environ.get("INFLUX_ORG", "bca182")
INFLUX_BUCKET = os.environ.get("INFLUX_BUCKET", "bca182")
INFLUX_TOKEN = os.environ.get("INFLUX_TOKEN", "")
DATA_DIR = Path(os.environ.get("DATA_DIR", "./data"))
MAX_BUFFER = 10_000
TIME_PERIOD_S = 30

logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
log = logging.getLogger("ingest")

stats = {"rx_total": 0, "rx_invalid": 0, "write_ok": 0, "write_fail": 0, "buffer_dropped": 0}
pending: list = []
pending_lock = threading.Lock()
pending_cv = threading.Condition(pending_lock)
stop = threading.Event()


# ---------------------------------------------------------------- helpers
def is_int(x) -> bool:
    return isinstance(x, int) and not isinstance(x, bool)


def is_num(x) -> bool:
    return isinstance(x, (int, float)) and not isinstance(x, bool)


def num_or_none(x, lo=None, hi=None):
    """Return a float if x is a number in [lo, hi]; None for null/out of range."""
    if x is None or not is_num(x):
        return None
    v = float(x)
    if (lo is not None and v < lo) or (hi is not None and v > hi):
        return None
    return v


def choose_ts(d: dict, rx_ms: int):
    ts = d.get("timestamp")
    if d.get("time_valid") is True and is_int(ts) and rx_ms - 600_000 <= ts <= rx_ms + 5_000:
        return ts, "device"
    return rx_ms, "server"


def dead_letter(topic: str, raw: bytes, why: str) -> None:
    stats["rx_invalid"] += 1
    log.warning("invalid message on %s: %s", topic, why)
    try:
        DATA_DIR.mkdir(parents=True, exist_ok=True)
        with open(DATA_DIR / "dead_letter.jsonl", "a", encoding="utf-8") as f:
            f.write(json.dumps({"rx_ms": int(time.time() * 1000), "topic": topic, "why": why,
                                "payload": raw.decode("utf-8", "replace")[:2000]}) + "\n")
    except OSError:
        pass


def enqueue(points) -> None:
    with pending_cv:
        pending.extend(points)
        overflow = len(pending) - MAX_BUFFER
        if overflow > 0:
            del pending[:overflow]
            stats["buffer_dropped"] += overflow
        pending_cv.notify()


# ---------------------------------------------------------------- validation
def validate(kind: str, d) -> str | None:
    if not isinstance(d, dict):
        return "payload is not a JSON object"
    if d.get("v") != 1:
        return "v must be 1"
    if not isinstance(d.get("device_id"), str) or not d["device_id"]:
        return "device_id missing"
    if kind == "telemetry":
        for k in ("boot_id", "seq", "uptime_ms"):
            if not is_int(d.get(k)):
                return f"{k} must be an integer"
        if not isinstance(d.get("time_valid"), bool):
            return "time_valid must be boolean"
        for k in ("temperature_c", "humidity_pct", "light_lux"):
            if d.get(k) is not None and not is_num(d.get(k)):
                return f"{k} must be a number or null"
    elif kind == "event":
        if not isinstance(d.get("type"), str):
            return "type missing"
        if not is_num(d.get("value")):
            return "value must be a number"
    elif kind == "status":
        if not isinstance(d.get("online"), bool):
            return "online must be boolean"
    elif kind == "ack":
        if d.get("result") not in ("accepted", "rejected"):
            return "result must be accepted/rejected"
    return None


# ---------------------------------------------------------------- mapping (PRD 8.2)
def map_telemetry(d: dict, rx_ms: int):
    ts, src = choose_ts(d, rx_ms)
    tags = {"device_id": d["device_id"], "group_id": GROUP, "ts_source": src}

    def pt(name):
        p = Point(name).time(ts, WritePrecision.MS)
        for k, v in tags.items():
            p = p.tag(k, v)
        return p

    out = []
    env = pt("env")
    t = num_or_none(d.get("temperature_c"), -40, 85)
    h = num_or_none(d.get("humidity_pct"), 0, 100)
    if t is not None:
        env = env.field("temperature_c", t)
    if h is not None:
        env = env.field("humidity_pct", h)
    if t is not None or h is not None:
        out.append(env)

    light = pt("light").field("door_open", bool(d.get("door_open")))
    lux = num_or_none(d.get("light_lux"), 0, 100_000)
    if lux is not None:
        light = light.field("light_lux", lux)
    if is_int(d.get("proximity")):
        light = light.field("proximity", int(d["proximity"]))
    if is_int(d.get("proximity_max")):
        light = light.field("proximity_max", int(d["proximity_max"]))
    out.append(light)

    motion = pt("motion").field("shock_count", int(d.get("shock_count") or 0))
    a, g = d.get("accel_g"), d.get("gyro_dps")
    if isinstance(a, dict):
        for ax in "xyz":
            v = num_or_none(a.get(ax), -16, 16)
            if v is not None:
                motion = motion.field(f"a{ax}_g", v)
    if isinstance(g, dict):
        for ax in "xyz":
            v = num_or_none(g.get(ax), -2500, 2500)
            if v is not None:
                motion = motion.field(f"g{ax}_dps", v)
    for k in ("vib_rms_g", "peak_g", "tilt_deg"):
        v = num_or_none(d.get(k), 0, 360)
        if v is not None:
            motion = motion.field(k, v)
    out.append(motion)

    ok = d.get("sensor_ok") if isinstance(d.get("sensor_ok"), dict) else {}
    dev = (pt("device").field("seq", int(d["seq"])).field("boot_id", int(d["boot_id"]))
           .field("uptime_ms", int(d["uptime_ms"])).field("dropped", int(d.get("dropped") or 0))
           .field("aht10_ok", bool(ok.get("aht10"))).field("ap3216c_ok", bool(ok.get("ap3216c")))
           .field("icm20608_ok", bool(ok.get("icm20608"))).field("rx_ms", rx_ms))
    if src == "device":
        dev = dev.field("dev_ts_ms", int(d["timestamp"])).field("skew_ms", rx_ms - int(d["timestamp"]))
    out.append(dev)
    return out


def map_event(d: dict, rx_ms: int):
    ts, src = choose_ts(d, rx_ms)
    return [Point("event").tag("device_id", d["device_id"]).tag("group_id", GROUP).tag("type", d["type"])
            .tag("ts_source", src).field("value", float(d["value"])).field("unit", str(d.get("unit", "")))
            .field("seq", int(d.get("seq") or 0)).time(ts, WritePrecision.MS)]


# Last connectivity point written per device: (online 0/1, time ms). The offline LWT has no
# device time and is stamped on arrival. After a broker restart (test F-02, 2026-12-14) the
# broker redelivered an old LWT (QoS 1) to this persistent session, and it landed 6 s after the
# newer "online" status, so Grafana showed a false OFFLINE. Duplicates are dropped and
# connectivity points are kept in delivery order.
_conn_last: dict = {}


def _connectivity_time(dev: str, online: int, ts: int, is_lwt: bool):
    """Time for the connectivity point, or None to skip it as a duplicate."""
    prev = _conn_last.get(dev)
    if prev is not None:
        prev_online, prev_ts = prev
        if is_lwt and prev_online == 0:
            return None                      # already offline: redelivered offline notice
        if ts <= prev_ts:
            if online == prev_online:
                return None                  # retained copy / redelivery of an older status
            ts = prev_ts + 1                 # state change delivered later: keep the order
    _conn_last[dev] = (online, ts)
    return ts


def map_status(d: dict, rx_ms: int):
    ts, _ = choose_ts(d, rx_ms)
    is_lwt = d.get("reason") == "lwt"
    if is_lwt:
        ts = rx_ms
    online = 1 if d.get("online") else 0
    out = []
    conn_ts = _connectivity_time(d["device_id"], online, ts, is_lwt)
    if conn_ts is not None:
        c = (Point("connectivity").tag("device_id", d["device_id"]).tag("group_id", GROUP)
             .field("online", online).field("reason", str(d.get("reason", "")))
             .time(conn_ts, WritePrecision.MS))
        for k in ("reset_cause",):
            if isinstance(d.get(k), str):
                c = c.field(k, d[k])
        for k in ("fault_bits", "uptime_s", "heap_min", "reconnects"):
            if is_int(d.get(k)):
                c = c.field(k, int(d[k]))
        out.append(c)
    req, act = d.get("requested"), d.get("actual")
    if isinstance(req, dict) and isinstance(act, dict):
        out.append(Point("control_state").tag("device_id", d["device_id"]).tag("group_id", GROUP)
                   .field("indicator_req", str(req.get("indicator")))
                   .field("indicator_act", str(act.get("indicator")))
                   .field("alarm_armed_req", bool(req.get("alarm_armed")))
                   .field("alarm_armed_act", bool(act.get("alarm_armed")))
                   .field("buzzer_act", str(act.get("buzzer")))
                   .field("owner", str(act.get("owner")))
                   .field("source", str(req.get("source")))
                   .time(ts, WritePrecision.MS))
    return out


def map_ack(d: dict, rx_ms: int):
    ts, _ = choose_ts(d, rx_ms)
    act = d.get("actual") if isinstance(d.get("actual"), dict) else {}
    p = (Point("command").tag("device_id", d["device_id"]).tag("group_id", GROUP)
         .tag("command", str(d.get("command"))).tag("result", str(d.get("result")))
         .tag("reason", str(d.get("reason") or "none"))
         .field("cmd_id", str(d.get("cmd_id")))
         .field("requested", json.dumps(d.get("requested")))
         .field("actual_indicator", str(act.get("indicator")))
         .field("actual_buzzer", str(act.get("buzzer")))
         .field("actual_alarm_armed", bool(act.get("alarm_armed")))
         .field("actual_owner", str(act.get("owner")))
         .time(ts, WritePrecision.MS))
    if is_int(d.get("apply_ms")):
        p = p.field("apply_ms", int(d["apply_ms"]))
    return [p]


MAPPERS = {"telemetry": map_telemetry, "event": map_event, "status": map_status, "ack": map_ack}


# ---------------------------------------------------------------- MQTT
def publish_time(client: mqtt.Client) -> None:
    client.publish(f"{ROOT}/time", json.dumps({"epoch_ms": int(time.time() * 1000)}), qos=0)


def on_connect(client, userdata, flags, reason_code, properties):
    if reason_code.is_failure:
        log.error("MQTT connect refused: %s", reason_code)
        return
    log.info("MQTT connected to %s:%s, subscribing %s/#", MQTT_HOST, MQTT_PORT, ROOT)
    client.subscribe(f"{ROOT}/#", qos=1)
    publish_time(client)


def on_disconnect(client, userdata, flags, reason_code, properties):
    log.warning("MQTT disconnected (%s); paho reconnects with 1-60 s backoff", reason_code)


def on_message(client, userdata, msg):
    rx_ms = int(time.time() * 1000)
    kind = msg.topic[len(ROOT) + 1:] if msg.topic.startswith(ROOT + "/") else ""
    if kind not in MAPPERS:
        return   # cmd/*, time: not stored (commands are logged through their acks)
    stats["rx_total"] += 1
    try:
        d = json.loads(msg.payload.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as e:
        dead_letter(msg.topic, msg.payload, f"bad JSON: {e}")
        return
    why = validate(kind, d)
    if why:
        dead_letter(msg.topic, msg.payload, why)
        return
    try:
        enqueue(MAPPERS[kind](d, rx_ms))
    except (KeyError, TypeError, ValueError) as e:
        dead_letter(msg.topic, msg.payload, f"mapping failed: {e}")
        return
    if kind == "status" and d.get("online") and d.get("reason") in ("boot", "reconnect"):
        log.info("device %s online (%s): sending time now", d["device_id"], d.get("reason"))
        publish_time(client)


# ---------------------------------------------------------------- workers
def writer_loop(write_api) -> None:
    backoff = 1.0
    while not stop.is_set():
        with pending_cv:
            while not pending and not stop.is_set():
                pending_cv.wait(1.0)
            batch = pending[:500]
        if not batch:
            continue
        try:
            write_api.write(bucket=INFLUX_BUCKET, org=INFLUX_ORG, record=batch, write_precision=WritePrecision.MS)
            with pending_cv:
                del pending[:len(batch)]
            stats["write_ok"] += len(batch)
            backoff = 1.0
        except Exception as e:  # noqa: BLE001 - any client/network error: keep data, retry
            stats["write_fail"] += 1
            log.warning("InfluxDB write failed (%s); %d points buffered, retry in %.0f s",
                        type(e).__name__, len(pending), backoff)
            stop.wait(backoff)
            backoff = min(backoff * 2, 60.0)


def time_loop(client: mqtt.Client) -> None:
    while not stop.wait(TIME_PERIOD_S):
        if client.is_connected():
            publish_time(client)


def health_loop() -> None:
    while not stop.wait(60):
        log.info("health %s buffered=%d", stats, len(pending))
        enqueue([Point("ingest_health").tag("instance", f"ingest-{GROUP}")
                 .field("rx_total", stats["rx_total"]).field("rx_invalid", stats["rx_invalid"])
                 .field("write_ok", stats["write_ok"]).field("write_fail", stats["write_fail"])
                 .field("buffered", len(pending)).time(int(time.time() * 1000), WritePrecision.MS)])


def main() -> int:
    if not INFLUX_TOKEN or not MQTT_USER:
        log.error("INFLUX_TOKEN / MQTT_USER not set (see backend/.env)")
        return 2
    influx = InfluxDBClient(url=INFLUX_URL, token=INFLUX_TOKEN, org=INFLUX_ORG, timeout=10_000)
    write_api = influx.write_api(write_options=SYNCHRONOUS)

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"ingest-{GROUP}", clean_session=False)
    client.username_pw_set(MQTT_USER, MQTT_PASS)
    client.on_connect = on_connect
    client.on_disconnect = on_disconnect
    client.on_message = on_message
    client.reconnect_delay_set(min_delay=1, max_delay=60)

    threading.Thread(target=writer_loop, args=(write_api,), daemon=True).start()
    threading.Thread(target=time_loop, args=(client,), daemon=True).start()
    threading.Thread(target=health_loop, daemon=True).start()

    def shutdown(*_):
        stop.set()
        client.disconnect()

    signal.signal(signal.SIGTERM, shutdown)
    signal.signal(signal.SIGINT, shutdown)
    log.info("ingest for %s -> %s bucket %s", ROOT, INFLUX_URL, INFLUX_BUCKET)
    client.connect_async(MQTT_HOST, MQTT_PORT, keepalive=30)
    client.loop_forever(retry_first_connection=True)
    influx.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
