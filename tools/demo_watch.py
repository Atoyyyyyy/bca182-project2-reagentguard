#!/usr/bin/env python3
"""Hands-on demo recorder (test matrix P-03..P-12, C-05).

Logs every event and status change from the board to tests/results/demo_<time>.csv.
When a button press makes the owner LOCAL and the presses have stopped for 4 s,
it runs C-05 automatically: `indicator ON` (expect LOCAL_OVERRIDE) and then
`indicator OFF` (expect accepted, OFF is always allowed).

  python tools/demo_watch.py --minutes 15
"""
import argparse
import csv
import datetime as dt
import json
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cmd_client import ROOT, Client, load_env  # noqa: E402


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--minutes", type=float, default=15)
    args = ap.parse_args()

    cl = Client(load_env())
    out = ROOT / "tests" / "results" / f"demo_{dt.datetime.now():%Y%m%d_%H%M%S}.csv"
    f = open(out, "w", newline="", encoding="utf-8")
    w = csv.writer(f)
    w.writerow(["pc_time", "topic", "summary", "payload"])
    lock = threading.Lock()
    state = {"owner": None, "last_status": 0.0, "c05_done": False}

    def record(topic, summary, payload):
        now = dt.datetime.now().strftime("%H:%M:%S.%f")[:-3]
        with lock:
            w.writerow([now, topic, summary, payload])
            f.flush()
        print(f"{now}  {topic:7s} {summary}", flush=True)

    def on_message(client, userdata, msg):
        kind = msg.topic.rsplit("/", 1)[-1]
        try:
            d = json.loads(msg.payload)
        except json.JSONDecodeError:
            return
        if kind == "event":
            record("event", f"{d.get('type')} value={d.get('value')}", msg.payload.decode())
        elif kind == "status":
            a = d.get("actual", {})
            state["owner"] = a.get("owner")
            state["last_status"] = time.monotonic()
            if d.get("reason") != "heartbeat":
                record("status", f"indicator={a.get('indicator')} buzzer={a.get('buzzer')} "
                                 f"armed={a.get('alarm_armed')} owner={a.get('owner')} "
                                 f"override_s_left={a.get('override_s_left')}", msg.payload.decode())
        elif kind == "ack":
            with cl.cv:
                cl.acks[d.get("cmd_id")] = (time.perf_counter(), d)
                cl.cv.notify_all()

    cl.c.on_message = on_message
    cl.c.subscribe([(f"{cl.root}/event", 1), (f"{cl.root}/status", 1)])
    print(f"recording to {out}", flush=True)

    end = time.monotonic() + args.minutes * 60
    while time.monotonic() < end:
        time.sleep(0.2)
        if (not state["c05_done"] and state["owner"] == "LOCAL"
                and time.monotonic() - state["last_status"] >= 4.0):
            state["c05_done"] = True
            for mode, expect in (("ON", "LOCAL_OVERRIDE"), ("OFF", None)):
                payload, ack, rtt = cl.send("indicator", {"mode": mode})
                got = (ack or {}).get("reason") if ack else "NO ACK"
                res = (ack or {}).get("result")
                ok = (res == "rejected" and got == expect) if expect else res == "accepted"
                record("C-05", f"indicator {mode} -> {res} reason={got} "
                               f"{'PASS' if ok else 'FAIL'}", payload)
    f.close()
    print(f"saved {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
