#!/usr/bin/env python3
"""Generate provisioning/dashboards/reagentguard.json (PRD 8.5).

Run after changing a panel:  python backend/grafana/build_dashboard.py
Bucket is "bca182" (INFLUX_BUCKET default). Thresholds mirror app_config.h.
"""
import json
from pathlib import Path

BUCKET = "bca182"
DS = {"type": "influxdb", "uid": "influxdb"}
TEMP_HIGH_C, RH_HIGH_PCT, DOOR_OPEN_LUX, PROX_NEAR = 32, 90, 10, 150

_panels = []
_id = [0]


def flux(measurement, fields, agg="mean", current=False, extra=""):
    rng = "range(start: -30d)" if current else "range(start: v.timeRangeStart, stop: v.timeRangeStop)"
    ffilter = " or ".join(f'r._field == "{f}"' for f in fields)
    q = (f'from(bucket: "{BUCKET}")\n  |> {rng}\n'
         f'  |> filter(fn: (r) => r._measurement == "{measurement}" and r.device_id == "${{device}}")\n'
         f'  |> filter(fn: (r) => {ffilter})\n'
         f'  |> group(columns: ["_field"])\n  |> sort(columns: ["_time"])\n')
    q += extra
    if current:
        q += "  |> last()\n"
    elif agg:
        q += f"  |> aggregateWindow(every: v.windowPeriod, fn: {agg}, createEmpty: false)\n"
    q += '  |> keep(columns: ["_time", "_field", "_value"])'
    return q


def panel(ptype, title, x, y, w, h, targets, field_config=None, options=None, desc=""):
    _id[0] += 1
    p = {
        "id": _id[0], "type": ptype, "title": title, "description": desc, "datasource": DS,
        "gridPos": {"x": x, "y": y, "w": w, "h": h},
        "targets": [{"refId": chr(65 + i), "datasource": DS, "query": q} for i, q in enumerate(targets)],
        "fieldConfig": field_config or {"defaults": {}, "overrides": []},
        "options": options or {},
    }
    _panels.append(p)
    return p


def thresholds(*steps):
    """steps: (color, value) with the first value None (base)."""
    return {"mode": "absolute", "steps": [{"color": c, "value": v} for c, v in steps]}


def override(field, props):
    return {"matcher": {"id": "byName", "options": field},
            "properties": [{"id": k, "value": v} for k, v in props.items()]}


TS_OPTS = {"legend": {"displayMode": "list", "placement": "bottom", "showLegend": True},
           "tooltip": {"mode": "multi", "sort": "none"}}


def ts_defaults(unit, th=None, line=False):
    d = {"unit": unit, "custom": {"drawStyle": "line", "lineWidth": 2, "fillOpacity": 8,
                                  "showPoints": "never", "spanNulls": False}}
    if th:
        d["thresholds"] = th
        if line:
            d["custom"]["thresholdsStyle"] = {"mode": "line+area" if False else "dashed"}
    return d


STAT_OPTS = {"reduceOptions": {"calcs": ["lastNotNull"], "fields": "", "values": False},
             "colorMode": "background", "graphMode": "none", "justifyMode": "center", "textMode": "value"}

# ---------------- row 0: current conditions ----------------
panel("stat", "Temperature now", 0, 0, 4, 4, [flux("env", ["temperature_c"], current=True)],
      {"defaults": {"unit": "celsius", "decimals": 1,
                    "thresholds": thresholds(("green", None), ("red", TEMP_HIGH_C))}, "overrides": []},
      STAT_OPTS, f"Red above TEMP_HIGH_C = {TEMP_HIGH_C} degC")
panel("stat", "Humidity now", 4, 0, 4, 4, [flux("env", ["humidity_pct"], current=True)],
      {"defaults": {"unit": "humidity", "decimals": 1,
                    "thresholds": thresholds(("green", None), ("red", RH_HIGH_PCT))}, "overrides": []},
      STAT_OPTS, f"Red above RH_HIGH_PCT = {RH_HIGH_PCT} %RH")
panel("stat", "Cabinet door", 8, 0, 4, 4,
      [flux("light", ["door_open"], current=True,
            extra='  |> map(fn: (r) => ({r with _value: if r._value then 1 else 0}))\n')],
      {"defaults": {"mappings": [{"type": "value", "options": {
          "0": {"text": "CLOSED", "color": "green"}, "1": {"text": "OPEN", "color": "orange"}}}],
          "thresholds": thresholds(("green", None))}, "overrides": []}, STAT_OPTS)
panel("stat", "Device", 12, 0, 4, 4, [flux("connectivity", ["online"], current=True)],
      {"defaults": {"mappings": [{"type": "value", "options": {
          "0": {"text": "OFFLINE", "color": "red"}, "1": {"text": "ONLINE", "color": "green"}}}],
          "thresholds": thresholds(("red", None))}, "overrides": []}, STAT_OPTS,
      "Last status message: online, or offline from the broker's Last Will")
panel("stat", "Seconds since last telemetry", 16, 0, 4, 4,
      [f'from(bucket: "{BUCKET}")\n  |> range(start: -30d)\n'
       f'  |> filter(fn: (r) => r._measurement == "device" and r.device_id == "${{device}}" and r._field == "seq")\n'
       '  |> group()\n  |> last()\n'
       '  |> map(fn: (r) => ({_time: r._time, _value: float(v: int(v: now()) - int(v: r._time)) / 1000000000.0}))'],
      {"defaults": {"unit": "s", "decimals": 0,
                    "thresholds": thresholds(("green", None), ("orange", 10), ("red", 30))}, "overrides": []},
      STAT_OPTS, "Telemetry is expected every 5 s. Green < 10 s, amber < 30 s, red >= 30 s")
panel("stat", "Last telemetry received", 20, 0, 4, 4,
      [f'from(bucket: "{BUCKET}")\n  |> range(start: -30d)\n'
       f'  |> filter(fn: (r) => r._measurement == "device" and r.device_id == "${{device}}" and r._field == "rx_ms")\n'
       '  |> group()\n  |> last()\n  |> keep(columns: ["_time", "_value"])'],
      {"defaults": {"unit": "dateTimeAsLocal", "thresholds": thresholds(("blue", None))}, "overrides": []},
      {**STAT_OPTS, "colorMode": "none"})

# ---------------- environment / light ----------------
panel("timeseries", "Temperature and humidity", 0, 4, 12, 8,
      [flux("env", ["temperature_c", "humidity_pct"])],
      {"defaults": ts_defaults("celsius"),
       "overrides": [
           override("temperature_c", {"displayName": "Temperature", "unit": "celsius",
                                      "thresholds": thresholds(("green", None), ("red", TEMP_HIGH_C)),
                                      "custom.thresholdsStyle": {"mode": "dashed"}}),
           override("humidity_pct", {"displayName": "Relative humidity", "unit": "humidity",
                                     "custom.axisPlacement": "right"})]},
      TS_OPTS, f"AHT21 (handout: AHT10), sampled every 2 s, 5 s means. Dashed red line = {TEMP_HIGH_C} degC limit")
panel("timeseries", "Ambient light (door open = bright)", 12, 4, 12, 8,
      [flux("light", ["light_lux"]),
       flux("light", ["door_open"], agg="max",
            extra='  |> map(fn: (r) => ({r with _value: if r._value then 1.0 else 0.0}))\n')],
      {"defaults": ts_defaults("lux", thresholds(("green", None), ("orange", DOOR_OPEN_LUX)), line=True),
       "overrides": [
           override("light_lux", {"displayName": "Ambient light", "custom.thresholdsStyle": {"mode": "dashed"}}),
           override("door_open", {"displayName": "Door open (1 = open)", "unit": "none", "min": 0, "max": 1,
                                  "custom.axisPlacement": "right", "custom.drawStyle": "line",
                                  "custom.lineInterpolation": "stepAfter", "custom.fillOpacity": 20})]},
      TS_OPTS, f"AP3216C ALS, sampled every 1 s. Door is OPEN when light > {DOOR_OPEN_LUX} lux for 2 samples")

# ---------------- proximity / motion ----------------
panel("timeseries", "Proximity (hand at the cabinet entrance)", 0, 12, 12, 8,
      [flux("light", ["proximity", "proximity_max"], agg="max")],
      {"defaults": ts_defaults("none", thresholds(("green", None), ("orange", PROX_NEAR)), line=True),
       "overrides": [override("proximity", {"displayName": "Proximity (last)"}),
                     override("proximity_max", {"displayName": "Proximity (window max)"})]},
      TS_OPTS, f"AP3216C PS counts 0-1023, sampled every 1 s. ACCESS event above {PROX_NEAR}")
panel("timeseries", "Motion: vibration, peak, tilt, shocks", 12, 12, 12, 8,
      [flux("motion", ["vib_rms_g", "peak_g", "tilt_deg"], agg="max"),
       flux("motion", ["shock_count"], agg="sum")],
      {"defaults": ts_defaults("accG"),
       "overrides": [
           override("vib_rms_g", {"displayName": "Vibration RMS", "unit": "accG"}),
           override("peak_g", {"displayName": "Peak |a|-1g", "unit": "accG",
                               "thresholds": thresholds(("green", None), ("red", 0.5)),
                               "custom.thresholdsStyle": {"mode": "dashed"}}),
           override("tilt_deg", {"displayName": "Tilt", "unit": "degree", "custom.axisPlacement": "right"}),
           override("shock_count", {"displayName": "Shocks", "unit": "none", "custom.drawStyle": "bars",
                                    "custom.axisPlacement": "right", "color": {"mode": "fixed", "fixedColor": "red"}})]},
      TS_OPTS, "ICM-20608 at 50 Hz; 5 s windows. SHOCK when peak > 0.5 g, TILT when > 15 deg for 2 s")

# ---------------- events / commands ----------------
panel("table", "Recent events", 0, 20, 12, 8,
      [f'from(bucket: "{BUCKET}")\n  |> range(start: v.timeRangeStart, stop: v.timeRangeStop)\n'
       f'  |> filter(fn: (r) => r._measurement == "event" and r.device_id == "${{device}}")\n'
       '  |> filter(fn: (r) => r._field == "value" or r._field == "unit")\n'
       '  |> pivot(rowKey: ["_time", "type"], columnKey: ["_field"], valueColumn: "_value")\n'
       '  |> group()\n  |> sort(columns: ["_time"], desc: true)\n  |> limit(n: 50)\n'
       '  |> keep(columns: ["_time", "type", "value", "unit"])'],
      {"defaults": {}, "overrides": [override("type", {"custom.cellOptions": {"type": "color-text"},
                                                      "mappings": [{"type": "value", "options": {
                                                          "SHOCK": {"color": "red"}, "TILT": {"color": "red"},
                                                          "TEMP_HIGH": {"color": "red"}, "RH_HIGH": {"color": "red"},
                                                          "DOOR_OPEN": {"color": "orange"},
                                                          "DOOR_OPEN_TOO_LONG": {"color": "orange"}}}]})]},
      {"showHeader": True}, "Discrete events detected on the board (bca182/<group>/event)")
panel("table", "Last 10 commands: requested vs actual (from acks)", 12, 20, 12, 8,
      [f'from(bucket: "{BUCKET}")\n  |> range(start: v.timeRangeStart, stop: v.timeRangeStop)\n'
       f'  |> filter(fn: (r) => r._measurement == "command" and r.device_id == "${{device}}")\n'
       '  |> pivot(rowKey: ["_time", "command", "result", "reason"], columnKey: ["_field"], valueColumn: "_value")\n'
       '  |> group()\n  |> sort(columns: ["_time"], desc: true)\n  |> limit(n: 10)\n'
       '  |> keep(columns: ["_time", "cmd_id", "command", "result", "reason", "requested", '
       '"actual_indicator", "actual_buzzer", "actual_alarm_armed", "actual_owner", "apply_ms"])'],
      {"defaults": {}, "overrides": [override("result", {"custom.cellOptions": {"type": "color-text"},
                                                        "mappings": [{"type": "value", "options": {
                                                            "accepted": {"color": "green"},
                                                            "rejected": {"color": "red"}}}]})]},
      {"showHeader": True}, "Every command is acknowledged with the state read back from the GPIO pins")

panel("state-timeline", "Indicator: commanded vs actual, and owner", 0, 28, 12, 7,
      [flux("control_state", ["indicator_req", "indicator_act", "owner"], agg=None)],
      {"defaults": {"color": {"mode": "palette-classic"}},
       "overrides": [override("indicator_req", {"displayName": "Requested"}),
                     override("indicator_act", {"displayName": "Actual"}),
                     override("owner", {"displayName": "Owner (AUTO/REMOTE/LOCAL)"})]},
      {"showValue": "auto", "mergeValues": True, "rowHeight": 0.8},
      "From status messages. Owner LOCAL = a button was pressed (remote raise commands rejected for 60 s)")
panel("state-timeline", "Connectivity", 12, 28, 12, 7,
      [flux("connectivity", ["online"], agg=None)],
      {"defaults": {"mappings": [{"type": "value", "options": {
          "0": {"text": "OFFLINE", "color": "red"}, "1": {"text": "ONLINE", "color": "green"}}}]},
       "overrides": [override("online", {"displayName": "Device"})]},
      {"showValue": "auto", "mergeValues": True, "rowHeight": 0.8})

# ---------------- reliability / health ----------------
panel("timeseries", "Telemetry continuity (messages per minute, expected 12)", 0, 35, 12, 7,
      [f'from(bucket: "{BUCKET}")\n  |> range(start: v.timeRangeStart, stop: v.timeRangeStop)\n'
       f'  |> filter(fn: (r) => r._measurement == "device" and r.device_id == "${{device}}" and r._field == "seq")\n'
       '  |> group()\n  |> aggregateWindow(every: 1m, fn: count, createEmpty: true)\n'
       '  |> map(fn: (r) => ({_time: r._time, _value: r._value, _field: "received per minute"}))'],
      {"defaults": {**ts_defaults("none", thresholds(("red", None), ("green", 12)), line=True),
                    "custom": {"drawStyle": "bars", "fillOpacity": 60, "thresholdsStyle": {"mode": "dashed"}}},
       "overrides": []}, TS_OPTS, "Sustained-run evidence: 12 per minute = no loss")
panel("stat", "Device health", 12, 35, 12, 7,
      [flux("device", ["uptime_ms"], current=True,
            extra='  |> map(fn: (r) => ({r with _value: float(v: r._value) / 1000.0}))\n'),
       flux("device", ["dropped"], current=True),
       flux("device", ["aht10_ok", "ap3216c_ok", "icm20608_ok"], current=True,
            extra='  |> map(fn: (r) => ({r with _value: if r._value then 1 else 0}))\n'),
       flux("connectivity", ["reset_cause"], current=True)],
      {"defaults": {"thresholds": thresholds(("green", None))},
       "overrides": [
           override("uptime_ms", {"displayName": "Uptime", "unit": "s"}),
           override("dropped", {"displayName": "Records dropped", "thresholds": thresholds(("green", None), ("red", 1))}),
           override("aht10_ok", {"displayName": "AHT21 OK", "mappings": [{"type": "value", "options": {
               "1": {"text": "OK", "color": "green"}, "0": {"text": "FAIL", "color": "red"}}}]}),
           override("ap3216c_ok", {"displayName": "AP3216C OK", "mappings": [{"type": "value", "options": {
               "1": {"text": "OK", "color": "green"}, "0": {"text": "FAIL", "color": "red"}}}]}),
           override("icm20608_ok", {"displayName": "ICM-20608 OK", "mappings": [{"type": "value", "options": {
               "1": {"text": "OK", "color": "green"}, "0": {"text": "FAIL", "color": "red"}}}]}),
           override("reset_cause", {"displayName": "Last reset cause", "color": {"mode": "fixed", "fixedColor": "blue"}})]},
      {**STAT_OPTS, "textMode": "value_and_name", "colorMode": "background"})

# ---------------- alerts (rules in provisioning/alerting/reagentguard_alerts.yml) ----------------
_id[0] += 1
_panels.append({
    "id": _id[0], "type": "alertlist", "title": "Active alerts",
    "description": "Grafana-managed rules: device silent > 30 s, temperature > 32 °C, humidity > 90 %RH, shock in the last minute",
    "gridPos": {"x": 0, "y": 42, "w": 24, "h": 6},
    "options": {"viewMode": "list", "groupMode": "default", "groupBy": [], "maxItems": 10,
                "sortOrder": 3, "dashboardAlerts": False, "alertName": "ReagentGuard",
                "alertInstanceLabelFilter": "", "showInstances": True,
                "stateFilter": {"firing": True, "pending": True, "noData": True, "normal": True, "error": True}},
})

dashboard = {
    "uid": "reagentguard",
    "title": "ReagentGuard",
    "description": "BCA182 Project 2 - reagent cabinet condition and access monitor (RT-Spark STM32F407)",
    "tags": ["bca182", "reagentguard"],
    "timezone": "browser",
    "schemaVersion": 39,
    "version": 1,
    "editable": True,
    "refresh": "5s",
    "time": {"from": "now-30m", "to": "now"},
    "timepicker": {"refresh_intervals": ["5s", "10s", "30s", "1m", "5m"]},
    "templating": {"list": [{
        "name": "device", "label": "Device", "type": "query", "datasource": DS,
        "query": f'import "influxdata/influxdb/schema"\nschema.tagValues(bucket: "{BUCKET}", tag: "device_id")',
        "definition": f'schema.tagValues(bucket: "{BUCKET}", tag: "device_id")',
        "refresh": 2, "includeAll": False, "multi": False, "sort": 1,
    }]},
    "annotations": {"list": []},
    "panels": _panels,
}

out = Path(__file__).parent / "provisioning" / "dashboards" / "reagentguard.json"
out.write_text(json.dumps(dashboard, indent=2) + "\n", encoding="utf-8")
print(f"wrote {out} ({len(_panels)} panels)")
