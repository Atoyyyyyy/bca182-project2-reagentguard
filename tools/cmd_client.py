#!/usr/bin/env python3
"""ReagentGuard command client (operator account) + latency trials (PRD 7.7, 10.5-10.6).

Examples
  python tools/cmd_client.py indicator BLINK --blink-ms 250
  python tools/cmd_client.py indicator ON
  python tools/cmd_client.py buzzer BEEP --duration-ms 500
  python tools/cmd_client.py buzzer LOCATE
  python tools/cmd_client.py buzzer SILENCE
  python tools/cmd_client.py alarm false
  python tools/cmd_client.py raw indicator '{"v":1,"cmd_id":"bad-1","mode":"PURPLE"}'   # rejection test
  python tools/cmd_client.py negative            # runs the malformed/invalid command set
  python tools/cmd_client.py trials -n 10        # RTT min/median/max -> tests/results/latency_*.csv

Reads broker + operator credentials and GROUP_ID from backend/.env.
RTT = time from publish (t0) to ack receipt (t1), both on this PC's clock.
"""
import argparse
import csv
import datetime as dt
import json
import statistics
import sys
import threading
import time
import uuid
from pathlib import Path

import paho.mqtt.client as mqtt

ROOT = Path(__file__).resolve().parents[1]


def load_env() -> dict:
    env = {}
    path = ROOT / "backend" / ".env"
    if not path.exists():
        sys.exit("backend/.env not found - run: python tools/make_secrets.py")
    for line in path.read_text(encoding="utf-8").splitlines():
        if "=" in line and not line.lstrip().startswith("#"):
            k, v = line.split("=", 1)
            env[k.strip()] = v.strip()
    return env


class Client:
    def __init__(self, env: dict):
        self.group = env.get("GROUP_ID", "reagentguard")
        self.root = f"bca182/{self.group}"
        self.device_id = f"spark-{self.group}-01"
        self.acks = {}
        self.cv = threading.Condition()
        self.c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"operator-{uuid.uuid4().hex[:6]}")
        self.c.username_pw_set(env["MQTT_OPERATOR_USER"], env["MQTT_OPERATOR_PASS"])
        self.c.on_message = self.on_message
        self.c.connect(env.get("MQTT_HOST", "127.0.0.1"), int(env.get("MQTT_PORT", "1883")), keepalive=30)
        self.c.subscribe(f"{self.root}/ack", qos=1)
        self.c.loop_start()
        time.sleep(0.5)

    def on_message(self, client, userdata, msg):
        t1 = time.perf_counter()
        try:
            d = json.loads(msg.payload)
        except json.JSONDecodeError:
            return
        with self.cv:
            self.acks[d.get("cmd_id")] = (t1, d)
            self.cv.notify_all()

    def send(self, kind: str, body: dict | str, cmd_id: str | None = None, timeout: float = 5.0, retain=False):
        if isinstance(body, dict):
            cmd_id = cmd_id or f"c-{uuid.uuid4().hex[:8]}"
            payload = json.dumps({"v": 1, "cmd_id": cmd_id, "device_id": self.device_id, **body})
        else:
            payload = body
        t0 = time.perf_counter()
        self.c.publish(f"{self.root}/cmd/{kind}", payload, qos=1, retain=retain).wait_for_publish(3)
        deadline = t0 + timeout
        with self.cv:
            while True:
                hit = self.acks.pop(cmd_id, None) if cmd_id else None
                if hit is None and cmd_id is None and None in self.acks:
                    hit = self.acks.pop(None)
                if hit:
                    t1, ack = hit
                    return payload, ack, (t1 - t0) * 1000.0
                left = deadline - time.perf_counter()
                if left <= 0:
                    return payload, None, None
                self.cv.wait(left)


def show(payload, ack, rtt):
    print(f"-> {payload}")
    if ack is None:
        print("<- no ack within timeout (is the board online?)")
        return
    a = ack.get("actual", {})
    print(f"<- {ack.get('result')}  reason={ack.get('reason')}  RTT={rtt:.0f} ms  apply_ms={ack.get('apply_ms')}")
    print(f"   actual: indicator={a.get('indicator')} led_red={a.get('led_red')} led_blue={a.get('led_blue')} "
          f"buzzer={a.get('buzzer')} armed={a.get('alarm_armed')} owner={a.get('owner')}")


def negative_suite(cl: Client):
    dev = cl.device_id
    cases = [
        ("malformed JSON", "indicator", '{"v":1,"cmd_id":"neg-json","mode":', None, "MALFORMED_JSON"),
        ("unknown mode", "indicator", {"mode": "PURPLE"}, "neg-mode", "UNKNOWN_VALUE"),
        ("blink out of range", "indicator", {"mode": "BLINK", "blink_ms": 5}, "neg-range", "OUT_OF_RANGE"),
        ("wrong device", "indicator", json.dumps({"v": 1, "cmd_id": "neg-dev", "device_id": "spark-other-01",
                                                  "mode": "ON"}), "neg-dev", "WRONG_DEVICE"),
        ("unknown field", "buzzer", {"action": "BEEP", "duration_ms": 100, "volume": 11}, "neg-field", "UNKNOWN_FIELD"),
        ("missing field", "buzzer", {"action": "BEEP"}, "neg-missing", "MISSING_FIELD"),
        ("bad type", "alarm", {"armed": "yes"}, "neg-type", "BAD_TYPE"),
        ("bad version", "alarm", json.dumps({"v": 2, "cmd_id": "neg-ver", "device_id": dev, "armed": True}),
         "neg-ver", "BAD_VERSION"),
        ("unknown command", "servo", {"angle": 90}, "neg-cmd", "UNKNOWN_COMMAND"),
    ]
    rows = []
    for name, kind, body, cid, expect in cases:
        payload, ack, rtt = cl.send(kind, body, cmd_id=cid)
        got = ack.get("reason") if ack else "NO ACK"
        ok = ack is not None and ack.get("result") == "rejected" and got == expect
        rows.append((name, expect, got, "PASS" if ok else "FAIL"))
        print(f"{'PASS' if ok else 'FAIL'}  {name:20s} expected {expect:16s} got {got}")
        time.sleep(0.4)
    # duplicate id: send the same valid command twice
    cid = f"dup-{uuid.uuid4().hex[:6]}"
    cl.send("indicator", {"mode": "OFF"}, cmd_id=cid)
    time.sleep(0.4)
    _, ack, _ = cl.send("indicator", {"mode": "OFF"}, cmd_id=cid)
    got = ack.get("reason") if ack else "NO ACK"
    ok = got == "DUPLICATE_ID"
    rows.append(("duplicate cmd_id", "DUPLICATE_ID", got, "PASS" if ok else "FAIL"))
    print(f"{'PASS' if ok else 'FAIL'}  {'duplicate cmd_id':20s} expected DUPLICATE_ID     got {got}")
    cl.send("indicator", {"mode": "AUTO"})   # restore the normal status display after the suite
    out = ROOT / "tests" / "results" / f"negative_{dt.datetime.now():%Y%m%d_%H%M%S}.csv"
    out.parent.mkdir(parents=True, exist_ok=True)
    with open(out, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["case", "expected_reason", "observed_reason", "result"])
        w.writerows(rows)
    print(f"saved {out}")


def trials(cl: Client, n: int, gap: float):
    seq = [("indicator", {"mode": "ON"}), ("indicator", {"mode": "OFF"}),
           ("indicator", {"mode": "BLINK", "blink_ms": 250}), ("buzzer", {"action": "BEEP", "duration_ms": 100})]
    rows, rtts = [], []
    for i in range(n):
        kind, body = seq[i % len(seq)]
        payload, ack, rtt = cl.send(kind, body)
        res = ack.get("result") if ack else "timeout"
        act = (ack or {}).get("actual", {})
        rows.append([i + 1, json.loads(payload)["cmd_id"], kind, json.dumps(body), res,
                     f"{rtt:.1f}" if rtt else "", (ack or {}).get("apply_ms"), act.get("indicator"), act.get("buzzer")])
        if rtt is not None and res == "accepted":
            rtts.append(rtt)
        print(f"trial {i + 1:2d}: {kind:9s} {json.dumps(body):40s} -> {res:9s} RTT {rtt or 0:7.1f} ms")
        time.sleep(gap)
    out = ROOT / "tests" / "results" / f"latency_{dt.datetime.now():%Y%m%d_%H%M%S}.csv"
    out.parent.mkdir(parents=True, exist_ok=True)
    with open(out, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["trial", "cmd_id", "command", "body", "result", "rtt_ms", "apply_ms", "actual_indicator", "actual_buzzer"])
        w.writerows(rows)
    if rtts:
        print(f"\n{len(rtts)}/{n} accepted.  RTT min {min(rtts):.1f} ms  median {statistics.median(rtts):.1f} ms  "
              f"max {max(rtts):.1f} ms")
    print(f"saved {out}")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("indicator"); p.add_argument("mode", choices=["OFF", "ON", "BLINK", "AUTO"]); p.add_argument("--blink-ms", type=int)
    p = sub.add_parser("buzzer"); p.add_argument("action", choices=["BEEP", "SILENCE", "LOCATE"]); p.add_argument("--duration-ms", type=int, default=None)
    p = sub.add_parser("alarm"); p.add_argument("armed", choices=["true", "false"])
    p = sub.add_parser("raw"); p.add_argument("kind"); p.add_argument("payload"); p.add_argument("--retain", action="store_true")
    p.add_argument("--keep-retained", action="store_true",
                   help="leave the retained message on the broker (C-06: reset the board, it must reject the replay)")
    p = sub.add_parser("clear-retained"); p.add_argument("kind")
    sub.add_parser("negative")
    p = sub.add_parser("trials"); p.add_argument("-n", type=int, default=10); p.add_argument("--gap", type=float, default=1.5)
    args = ap.parse_args()

    cl = Client(load_env())
    if args.cmd == "indicator":
        body = {"mode": args.mode}
        if args.blink_ms is not None:
            body["blink_ms"] = args.blink_ms
        show(*cl.send("indicator", body))
    elif args.cmd == "buzzer":
        body = {"action": args.action}
        if args.action == "BEEP":
            body["duration_ms"] = args.duration_ms or 300
        elif args.duration_ms is not None:
            body["duration_ms"] = args.duration_ms
        show(*cl.send("buzzer", body))
    elif args.cmd == "alarm":
        show(*cl.send("alarm", {"armed": args.armed == "true"}))
    elif args.cmd == "raw":
        try:
            cid = json.loads(args.payload).get("cmd_id")
        except (json.JSONDecodeError, AttributeError):
            cid = None
        show(*cl.send(args.kind, args.payload, cmd_id=cid, retain=args.retain))
        # A live subscriber receives RETAIN=0 (MQTT 3.1.1 section 3.3.1.3); only the replay after the
        # board reconnects carries RETAIN=1. Clear the message unless the replay test needs it.
        if args.retain and not args.keep_retained:
            cl.c.publish(f"{cl.root}/cmd/{args.kind}", b"", qos=1, retain=True).wait_for_publish(3)
    elif args.cmd == "clear-retained":
        cl.c.publish(f"{cl.root}/cmd/{args.kind}", b"", qos=1, retain=True).wait_for_publish(3)
        print(f"cleared retained message on {cl.root}/cmd/{args.kind}")
    elif args.cmd == "negative":
        negative_suite(cl)
    elif args.cmd == "trials":
        trials(cl, args.n, args.gap)
    cl.c.loop_stop()
    cl.c.disconnect()
    return 0


if __name__ == "__main__":
    sys.exit(main())
