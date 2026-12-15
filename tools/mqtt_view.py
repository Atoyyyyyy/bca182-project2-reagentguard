#!/usr/bin/env python3
"""Live MQTT viewer for ReagentGuard (screenshot-friendly; no password is shown).

Subscribes to bca182/<group>/# with the operator account from backend/.env and
prints every message with its arrival time, topic and JSON payload:
telemetry (white), event (yellow), status (magenta), cmd (cyan),
ack accepted (green), ack rejected (red). The 30 s time-sync topic is hidden
unless --show-time is given.

  python tools/mqtt_view.py
  python tools/mqtt_view.py --show-time
"""
import argparse
import datetime as dt
import json
import os
import sys
import uuid
from pathlib import Path

import paho.mqtt.client as mqtt

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cmd_client import load_env  # noqa: E402

RESET, DIM = "\033[0m", "\033[2m"
COLOURS = {"telemetry": "\033[97m", "event": "\033[1;93m", "status": "\033[1;95m",
           "cmd": "\033[1;96m", "time": "\033[2m"}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--show-time", action="store_true", help="also show the time-sync messages")
    args = ap.parse_args()

    env = load_env()
    root = f"bca182/{env.get('GROUP_ID', 'reagentguard')}"
    os.system("")  # enable ANSI colours in Windows consoles

    def on_connect(client, userdata, flags, rc, props=None):
        print(f"{DIM}connected to {env.get('MQTT_HOST', '127.0.0.1')}:{env.get('MQTT_PORT', '1883')} "
              f"as the operator account, subscribed to {root}/#{RESET}\n", flush=True)
        client.subscribe(f"{root}/#", qos=1)

    def on_message(client, userdata, msg):
        kind = msg.topic[len(root) + 1:].split("/")[0]
        if kind == "time" and not args.show_time:
            return
        text = msg.payload.decode("utf-8", errors="replace")
        colour = COLOURS.get(kind, "")
        if kind == "ack":
            try:
                colour = "\033[1;92m" if json.loads(text).get("result") == "accepted" else "\033[1;91m"
            except json.JSONDecodeError:
                colour = "\033[1;91m"
        flags = f" qos={msg.qos}" + (" retained" if msg.retain else "")
        now = dt.datetime.now().strftime("%H:%M:%S.%f")[:-3]
        print(f"{DIM}{now}{RESET} {colour}{msg.topic}{RESET}{DIM}{flags}{RESET}\n  {colour}{text}{RESET}",
              flush=True)

    c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"viewer-{uuid.uuid4().hex[:6]}")
    c.username_pw_set(env["MQTT_OPERATOR_USER"], env["MQTT_OPERATOR_PASS"])
    c.on_connect = on_connect
    c.on_message = on_message
    c.connect(env.get("MQTT_HOST", "127.0.0.1"), int(env.get("MQTT_PORT", "1883")), keepalive=30)
    try:
        c.loop_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
