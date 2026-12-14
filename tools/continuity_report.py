#!/usr/bin/env python3
"""Sustained-run report (PRD 10.8): expected vs received telemetry from InfluxDB.

  python tools/continuity_report.py --minutes 30
  python tools/continuity_report.py --start 2026-12-15T09:00:00 --minutes 30

Reports: expected messages (duration / 5 s), received, missing (seq gaps),
duplicates, resets (boot_id changes), offline periods (LWT), dropped counter,
timestamp source mix, and writes a Markdown summary to tests/results/.
"""
import argparse
import datetime as dt
import sys
from pathlib import Path

from influxdb_client import InfluxDBClient

ROOT = Path(__file__).resolve().parents[1]


def load_env() -> dict:
    env = {}
    for line in (ROOT / "backend" / ".env").read_text(encoding="utf-8").splitlines():
        if "=" in line and not line.lstrip().startswith("#"):
            k, v = line.split("=", 1)
            env[k.strip()] = v.strip()
    return env


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--minutes", type=float, default=30)
    ap.add_argument("--start", help="ISO start time (local); default = now - minutes")
    ap.add_argument("--period-s", type=float, default=5.0)
    args = ap.parse_args()

    env = load_env()
    group = env.get("GROUP_ID", "reagentguard")
    device = f"spark-{group}-01"
    bucket = env.get("INFLUX_BUCKET", "bca182")
    if args.start:
        start = dt.datetime.fromisoformat(args.start).astimezone(dt.timezone.utc)
    else:
        start = dt.datetime.now(dt.timezone.utc) - dt.timedelta(minutes=args.minutes)
    stop = start + dt.timedelta(minutes=args.minutes)
    rng = f'range(start: {start.strftime("%Y-%m-%dT%H:%M:%SZ")}, stop: {stop.strftime("%Y-%m-%dT%H:%M:%SZ")})'

    with InfluxDBClient(url=env.get("INFLUX_URL", "http://127.0.0.1:8086"), token=env["INFLUX_TOKEN"],
                        org=env.get("INFLUX_ORG", "bca182")) as c:
        q = c.query_api()
        tel = q.query(f'from(bucket: "{bucket}") |> {rng} '
                      f'|> filter(fn: (r) => r._measurement == "device" and r.device_id == "{device}") '
                      f'|> filter(fn: (r) => r._field == "seq" or r._field == "boot_id" or r._field == "dropped") '
                      f'|> pivot(rowKey: ["_time", "ts_source"], columnKey: ["_field"], valueColumn: "_value") '
                      f'|> group() |> sort(columns: ["_time"])')
        rows = [r.values for t in tel for r in t.records]
        con = q.query(f'from(bucket: "{bucket}") |> {rng} '
                      f'|> filter(fn: (r) => r._measurement == "connectivity" and r.device_id == "{device}" '
                      f'and r._field == "online") |> group() |> sort(columns: ["_time"])')
        conn = [(r.get_time(), r.get_value()) for t in con for r in t.records]

    expected = int(args.minutes * 60 / args.period_s)
    seen, dups, gaps, resets = set(), 0, 0, 0
    prev = None
    sources = {}
    for r in rows:
        key = (r.get("boot_id"), r.get("seq"))
        if key in seen:
            dups += 1
            continue
        seen.add(key)
        sources[r.get("ts_source")] = sources.get(r.get("ts_source"), 0) + 1
        if prev is not None:
            if r.get("boot_id") != prev.get("boot_id"):
                resets += 1
            elif r.get("seq") is not None and prev.get("seq") is not None and r["seq"] > prev["seq"] + 1:
                gaps += r["seq"] - prev["seq"] - 1
        prev = r
    received = len(seen)
    offline_events = sum(1 for _, v in conn if v == 0)
    dropped = rows[-1].get("dropped") if rows else None

    lines = [
        f"# Sustained-run report ({device})",
        "",
        f"Window: {start.isoformat()} to {stop.isoformat()} ({args.minutes:g} min)",
        "",
        "| Metric | Value |",
        "|---|---|",
        f"| Expected telemetry messages ({args.period_s:g} s period) | {expected} |",
        f"| Received (unique boot_id+seq) | {received} |",
        f"| Delivery ratio | {received / expected * 100:.1f} % |" if expected else "| Delivery ratio | n/a |",
        f"| Missing (seq gaps) | {gaps} |",
        f"| Duplicates (QoS 1 redelivery) | {dups} |",
        f"| Device resets (boot_id changes) | {resets} |",
        f"| Offline status messages (LWT) | {offline_events} |",
        f"| Device 'dropped' counter at end | {dropped} |",
        f"| Timestamp source | {sources} |",
    ]
    text = "\n".join(lines) + "\n"
    print(text)
    out = ROOT / "tests" / "results" / f"continuity_{dt.datetime.now():%Y%m%d_%H%M%S}.md"
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(text, encoding="utf-8")
    print(f"saved {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
