#!/usr/bin/env python3
"""Record Grafana alert state changes (test T-05, screenshot S-14).

Polls Grafana's rule-state API every few seconds and prints a line whenever a
ReagentGuard rule instance changes state (Normal -> Pending -> Alerting -> Normal).
The Grafana admin login is read from backend/.env and never printed.

  python tools/alert_watch.py --minutes 3 --out tests/results/alerts_<time>.log
"""
import argparse
import base64
import datetime as dt
import json
import sys
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def load_env() -> dict:
    env = {}
    for line in (ROOT / "backend" / ".env").read_text(encoding="utf-8").splitlines():
        if "=" in line and not line.lstrip().startswith("#"):
            k, v = line.split("=", 1)
            env[k.strip()] = v.strip()
    return env


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--minutes", type=float, default=3)
    ap.add_argument("--every", type=float, default=2)
    ap.add_argument("--url", default="http://localhost:3000")
    ap.add_argument("--out", help="also append the lines to this file")
    args = ap.parse_args()

    env = load_env()
    auth = base64.b64encode(f"{env['GRAFANA_ADMIN_USER']}:{env['GRAFANA_ADMIN_PASS']}".encode()).decode()
    req = urllib.request.Request(f"{args.url}/api/prometheus/grafana/api/v1/rules",
                                 headers={"Authorization": f"Basic {auth}"})
    out = open(args.out, "a", encoding="utf-8") if args.out else None

    def emit(text):
        line = f"{dt.datetime.now():%H:%M:%S}  {text}"
        print(line, flush=True)
        if out:
            out.write(line + "\n")
            out.flush()

    last = {}
    end = time.monotonic() + args.minutes * 60
    while time.monotonic() < end:
        try:
            with urllib.request.urlopen(req, timeout=5) as r:
                data = json.load(r)
        except OSError as e:
            emit(f"Grafana not reachable: {e}")
            time.sleep(args.every)
            continue
        for g in data["data"]["groups"]:
            for rule in g["rules"]:
                if not rule["name"].startswith("ReagentGuard"):
                    continue
                for a in rule.get("alerts") or [{"labels": {}, "state": "Normal", "value": ""}]:
                    key = (rule["name"], a["labels"].get("device_id", "-"))
                    state = a["state"]
                    if last.get(key) != state:
                        summary = (a.get("annotations") or {}).get("summary", "") if state.startswith("Alerting") else ""
                        emit(f"{rule['name']:34s} {key[1]:22s} {last.get(key, 'start'):>16s} -> {state:16s} {summary}")
                        last[key] = state
        time.sleep(args.every)
    if out:
        out.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
