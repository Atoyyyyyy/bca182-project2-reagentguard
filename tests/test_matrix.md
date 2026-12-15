# Verification matrix — ReagentGuard

Tested on the real RT-Spark board (ST-LINK VCP on COM3) on **2026-12-14, 20:48–22:36 (UTC+8)**, with the Docker
backend (Mosquitto 2.0.20 with passwords and ACL, InfluxDB 2.7, Grafana 11.3, ingest service).
P-03 and P-05 were re-tested on **2026-12-15, 09:10–09:18**.
All evidence is in `tests/results/`. Times below are local times from the logs.
Handout categories: onboard peripherals, FreeRTOS behaviour, telemetry/persistence, remote command, failure/recovery, sustained run.

## Summary

| Category | Tests | Pass | Partial / pending |
|---|---|---|---|
| Build and platform | 3 | 3 | — |
| Onboard peripherals | 13 | 13 | P-03 and P-05 passed on the 2026-12-15 re-test |
| FreeRTOS behaviour | 4 | 4 | — |
| Telemetry and persistence | 5 | 5 | — |
| Remote command | 7 | 7 | — |
| Failure and recovery | 5 | 5 | F-02 and F-03 passed after fixes (see section 9) |
| Sustained run | 2 | 2 | — |

## 1. Build and platform
| ID | Test / condition | Expected | Observed | Result | Evidence |
|---|---|---|---|---|---|
| B-01 | `pio run` in `firmware/` | `SUCCESS`, RAM ≈ 57 %, Flash ≈ 6 % | `SUCCESS`, no warnings. RAM 58.4 % (76,576 B), Flash 5.7 % (59,896 B) with the final firmware | Pass | `build_20261214.txt` |
| B-02 | `pio run -t upload` (ST-LINK) | `Verified OK`, board restarts | OpenOCD over ST-LINK V2J47M34 (target 3.24 V): `** Verified OK **`, board restarts, reset cause `SW` | Pass | `serial_20261214_220005.log` (boot 22:02:42) |
| B-03 | Boot log | `SYSCLK 168000000 Hz (HSE 8 MHz + PLL)`, reset cause, boot_id | `SYSCLK 168000000 Hz (HSE 8 MHz + PLL), reset cause SW`, `boot_id` printed, free heap 35,256 B after init | Pass | `serial_20261214_220005.log` |

## 2. Onboard peripherals
| ID | Test / condition | Expected | Observed | Result | Evidence |
|---|---|---|---|---|---|
| P-01 | I2C2 scan at boot | `0x1E` (AP3216C) and `0x68` (ICM-20608) present | `I2C2 scan: 0x10 0x1E 0x68`. 0x10 also answers; it is not used by this project (device TO VERIFY on the schematic) | Pass | serial log |
| P-02 | ICM WHO_AM_I | `0xAF` | `WHO_AM_I=0xAF, expect 0xAF` | Pass | serial log |
| P-03 | AHT21: breath / warm finger | T and RH rise; return after release; TEMP_HIGH if > 32 °C | Breath: RH 79 → 100 %, `RH_HIGH` 90.37 % at 21:01:13, `RH_OK` 87.98 % at 21:02:49. Temperature peaked at 31.83 °C (room 30.5 °C), so `TEMP_HIGH` was not reached. **Re-test 2026-12-15** (fingertip held on the sensor): `RH_HIGH` 90.12 % at 09:10:06, `TEMP_HIGH` 32.05 °C at 09:11:00 (peak 33.07 °C), `TEMP_OK` 31.30 °C at 09:11:16 (below the 31.5 °C hysteresis point), `RH_OK` 87.80 % at 09:13:32; all four also in InfluxDB | Pass | `demo_20261214_205726.csv`, `02_sensor_charts.png`, `retest_p03_p05_20261215.md` |
| P-04 | AP3216C light: phone torch ≥ 3 s, then off | lux > 10 → DOOR_OPEN; back below → DOOR_CLOSED | `DOOR_OPEN` 87.48 lux at 21:02:22, `DOOR_CLOSED` 0.36 lux at 21:02:28; repeated 4 times | Pass | demo CSV, `02_sensor_charts.png` |
| P-05 | AP3216C proximity: fingertip/palm ~1 cm, 3× | proximity > 150 each time; ACCESS event | Round 1 (palm higher up): peaks 46–119, no event. Round 2 (fingertip close): `ACCESS` 1023 at 21:08:39 and 189 at 21:08:45 (2 of 3 attempts). **Re-test 2026-12-15** (fingertip held over the sensor ≥ 2 s, since an access needs 2 consecutive 1 s samples above 150): `ACCESS` 1023 at 09:16:14, 09:16:32 and 09:18:01 (3 of 3), all three in InfluxDB. A quick tap shorter than 2 s is ignored by design | Pass | demo CSV, Influx `proximity_max`, `retest_p03_p05_20261215.md` |
| P-06 | ICM: board flat | accel z ≈ 1.0 g, x,y ≈ 0 | Rest vector (−0.043, 0.054, 1.037) g. The 4 % scale offset is removed by measuring vibration against the rest magnitude | Pass | serial log, telemetry |
| P-07 | ICM: tap the board firmly | SHOCK event, peak_g > 0.5, alarm beep (armed) | `SHOCK` 0.545 g at 21:03:17 (armed, alarm burst) | Pass | serial log |
| P-08 | ICM: tilt > 15° for 2 s, then back | TILT then TILT_CLEAR | `TILT` 41.4° at 21:03:04, `TILT_CLEAR` 11.98° at 21:03:06 (cleared below 12°); repeated many times during the demos | Pass | serial log, `02_sensor_charts.png` |
| P-09 | LEFT button 4× | indicator OFF → ON → BLINK → AUTO, owner LOCAL | `button LEFT: indicator -> OFF / ON / BLINK / AUTO (LOCAL)`; LED changes confirmed by eye | Pass | serial log, `03_events_commands_indicator.png` |
| P-10 | Hold the board tilted (alarm repeats every 2 s), press RIGHT | beeping stops and stays off while still tilted | `TILT` 21:45:08, `button RIGHT: silence` 21:45:18, board still tilted until 21:45:21; repeated at 21:46:54 / 21:47:10. (Before fix `ca4c66c` the alarm was one 0.8 s burst, see section 9) | Pass (video pending) | `serial_20261214_204831.log` |
| P-11 | UP | alarm DISARMED/ARMED toggles | `button UP: alarm DISARMED` 21:03:31.17, `ARMED` 21:03:31.67 | Pass | serial log |
| P-12 | DOWN long-press 3 s, then release | `LOCAL override ended (DOWN long-press)` → AUTO; release does not re-capture the tilt rest vector | 21:45:32 and 21:47:20: `LOCAL override ended (DOWN long-press) -> AUTO`, no re-capture on release (bug seen at 21:09:40 before fix `ca4c66c`) | Pass | serial log |
| P-13 | Pins documented (PRD §3.5) | each used pin confirmed by an observed effect | PF11/PF12 LEDs (debugger ODR read + visual), PB0 buzzer (beeps), PC0/PC1/PC4/PC5 buttons (all 4 logged), PF0/PF1 I2C2 (0x1E/0x68), PE0/PE1 soft I2C (AHT21 status 0x18), PA9/PA10 USART1 (link to the bridge) | Pass | logs above |

## 3. FreeRTOS task behaviour
| ID | Test / condition | Expected | Observed | Result | Evidence |
|---|---|---|---|---|---|
| R-01 | Health line every 30 s | all 5 tasks > 20 % stack headroom; heap min stable | 61 lines per 30-min run. Least headroom: ControlTask 258/512 words (50 %). Heap min 33,232 B, constant | Pass | `health_and_skew_*.md` |
| R-02 | Sensor period | records 5.000 s apart | 359 intervals, mean 5.0002 s. Log lines alternate 4.919 / 5.081 s because every other line waits for the 80 ms AHT21 conversion; telemetry timestamps are exactly 5.000 s apart | Pass | `serial_20261214_204831.log`, `telemetry_sample_20261214.json` |
| R-03 | Concurrency | buttons/commands while publishing: instant reaction, no telemetry gap | Demos at 20:57–21:13 (buttons, tilts, commands) during the 30-min run: LED/buzzer reacted, run still 360/360 with 0 gaps | Pass | demo CSV, `continuity_20261214_212529.md` |
| R-04 | Watchdog | no unexpected resets during the 30-min run | 0 resets (boot_id unchanged) in both 30-min runs; IWDG on (~12 s) | Pass | continuity reports |

## 4. Telemetry and persistence
| ID | Test / condition | Expected | Observed | Result | Evidence |
|---|---|---|---|---|---|
| T-01 | Telemetry in broker | message every 5 s on `bca182/reagentguard/telemetry` | 3 consecutive messages (seq 37–39), QoS 1, timestamps 5.000 s apart (captured with a Python subscriber instead of MQTT Explorer) | Pass | `telemetry_sample_20261214.json` |
| T-02 | Same record in InfluxDB | env/light/motion/device points, ts_source=device | Latest points of all four measurements, tag `ts_source=device` | Pass | `influx_last_points_20261214.csv` |
| T-03 | Grafana | all panels show data, units, legends, time picker works | All 16 panels populated for the 20:55–21:25 window | Pass | `screenshots/01`–`04` |
| T-04 | Timestamp plausibility | `skew_ms` < 1000 ms | Run 1: 79 / 123 / 234 ms (min/mean/max, n=360). Run 2: 76 / 120 / 163 ms | Pass | `health_and_skew_*.md` |
| T-05 | Grafana alerts: stop ingest; tap the board; breathe on the AHT21 | `device silent` fires after 30 s and clears; `shock detected` fires on a tap | `device silent` fired 3 times (22:58:10, 23:11:20, 23:20:50; 32–37 s after ingest stopped) and cleared 4–8 s after restart, with no telemetry lost (36/36, 60/60, 72/72). `shock detected` fired on two taps (23:04:55, 23:06:55) and cleared after 1 min. On 2026-12-15, `humidity high` went Pending at 09:10:10 (96.8 %), Firing at 09:10:20 (100 %) and Normal at 09:13:20 (89.6 %). `temperature high` went Pending at 09:11:00 (33.07 °C) and back to Normal at 09:11:10: the finger kept the sensor above 32 °C for only about 16 s, so just one 10 s evaluation saw it and the rule's 10 s `for` period was not met | Pass | `alerts_20261214_225733.log`, `alerts_20261214_230034_live.log`, `continuity_20261214_230027.md`, `continuity_20261214_231540.md`, `continuity_20261214_232517.md`, `retest_p03_p05_20261215.md`, `screenshots/05_alerts_firing.png`, `screenshots/06_humidity_alert_firing.png` |

## 5. Remote command (≥ 2 valid + rejections)
| ID | Test / condition | Expected | Observed | Result | Evidence |
|---|---|---|---|---|---|
| C-01 | `indicator BLINK --blink-ms 250` | blue LED blinks; ack accepted, actual BLINK, owner REMOTE | accepted, RTT 80 ms, actual `indicator=BLINK owner=REMOTE` | Pass | `commands_c01_c03_20261214.md` |
| C-02 | `buzzer BEEP --duration-ms 500` | 0.5 s beep; ack accepted | accepted, RTT 78 ms, actual `buzzer=BEEP` | Pass | same file |
| C-03 | `alarm false` then tap | no alarm beep on SHOCK; ack accepted | `alarm false` accepted (actual `armed=False`, 22:06:32). Tap at 22:40:12: `SHOCK` 0.77 g logged, no alarm burst. `alarm true` re-armed at 22:40 (RTT 72 ms) | Pass | same file |
| C-04 | `negative` suite | every case rejected with the expected reason | 10/10: MALFORMED_JSON, UNKNOWN_VALUE, OUT_OF_RANGE, WRONG_DEVICE, UNKNOWN_FIELD, MISSING_FIELD, BAD_TYPE, BAD_VERSION, UNKNOWN_COMMAND, DUPLICATE_ID | Pass | `negative_20261214_205547.csv` |
| C-05 | Button press, then remote `indicator ON` within 60 s | rejected LOCAL_OVERRIDE; `indicator OFF` still accepted | 21:01:30: `ON` rejected `LOCAL_OVERRIDE`, `OFF` accepted | Pass | demo CSV |
| C-06 | Retained command | rejected RETAINED | Live delivery arrives with RETAIN=0 (MQTT 3.1.1 §3.3.1.3) and is processed. The replay after reconnect (board reflashed at 21:26:15) was rejected `RETAINED` 0.15 s after connect, then cleared | Pass | `serial_20261214_204831.log` |
| C-07 | Latency `trials -n 10` | min / median / max RTT reported | 10/10 accepted; RTT min 73.3 ms, median 76.6 ms, max 81.0 ms | Pass | `latency_20261214_205535.csv` |

## 6. Failure and recovery
| ID | Test / condition | Expected | Observed | Result | Evidence |
|---|---|---|---|---|---|
| F-01 | `docker compose stop mosquitto` 60 s | board offline, red heartbeat, sensing continues, queue ≤ 60; Grafana OFFLINE | 21:50:07: board offline at once (bridge sent `~D`), backoff 1-2-4-8-16-30 s, queue grew to 13, sensing continued; LWT → OFFLINE | Pass | `failure_tests_20261214_214834.log`, serial log |
| F-02 | `docker compose start mosquitto` | reconnect without reflash; backlog flushed | Reconnected 21:51:24 (16 s after broker start, inside the 30 s backoff), backlog flushed: 54/54, 0 gaps. A false OFFLINE record appeared (redelivered LWT); fixed in ingest `ff4c279`. Re-run 21:55: 36/36, connectivity clean | Pass (after fix) | `continuity_20261214_215247.md`, `continuity_20261214_215732.md`, `failure_tests_20261214_215445_rerun.log` |
| F-03 | Kill the bridge 60 s, restart | LWT offline → online; board notices within ~35 s; no telemetry lost | First run: board noticed after 33 s (keep-alive), **7 records lost** (20/27). Fixed in firmware `f174ccf`. Re-run 22:03: `requeued 7 unacknowledged message(s)`, 24/24, 0 gaps, 0 duplicates | Pass (after fix) | `failure_f03_bridge_*.log`, `continuity_20261214_220036.md` (before), `continuity_20261214_220504.md` (after) |
| F-04 | `docker compose stop ingest` 60 s, start | no telemetry lost | 21:48:35–21:49:36: broker queued for the persistent session; 54/54, 0 gaps | Pass | `continuity_20261214_215247.md` |
| F-05 | Buttons while offline | LED/buzzer respond locally | Bridge down: LEFT ×4 at 21:59:48–51 → OFF / ON / BLINK / AUTO | Pass | `failure_f03_bridge_20261214_215903.log` |

## 7. Sustained run (≥ 30 min)
| ID | Test / condition | Expected | Observed | Result | Evidence |
|---|---|---|---|---|---|
| S-01 | 30 min continuous + `continuity_report.py` | expected 360, received ≈ 360, 0 resets | Run 1 (20:55–21:25, fw `89971d2`, with the hands-on demos): 360/360. Run 2 (22:06–22:36, final fw `f174ccf`): 360/360. Both: 0 gaps, 0 duplicates, 0 resets, all device timestamps | Pass | `continuity_20261214_212529.md`, `continuity_20261214_223625.md` |
| S-02 | Health lines across the run | heap and stack stable, no faults | Heap 33,232 B flat, faults 0x00, stack headroom unchanged in both runs | Pass | `health_and_skew_*.md` |

## 8. Known limitations (justified exclusions)
| Item | Reason |
|---|---|
| RW007 onboard Wi-Fi not used | SPI-only NIC on this board → needs lwIP + RW007 driver port (2–3 weeks, PRD §6). MQTT runs on the board over a serial link instead |
| RTC not used for timestamps | No CR1220 cell fitted (time lost at power-off); time comes from the `/time` topic instead |
| LCD, LED matrix, IR, SPI flash, microSD | Not required by the scenario / time constraints; inventoried in PRD §3 |
| Transport security | Plain MQTT on a private network with per-account passwords + ACL; no TLS |
| Half-open link detection | If the bridge dies silently, the board needs the keep-alive timeout (~30–35 s) to notice. No data is lost (records are resent), but the LED shows "online" during that time |

## 9. Defects found during testing and fixed
| # | Found in | Symptom | Cause | Fix (commit) | Verified by |
|---|---|---|---|---|---|
| 1 | First boot | Reset loop, `configASSERT` in `queue.c` | I2C2 mutex used before `i2c2_init()` created it | `i2c2_init()` called in `main()` before the scheduler (initial commit) | B-03 |
| 2 | P-12 | DOWN long-press also re-captured the tilt reference on release, so the board alarmed while flat | Contact bounce on release produced a new falling edge | A press needs the button up for 50 ms first (`ca4c66c`) | P-12 |
| 3 | P-10 | Alarm was one 0.8 s burst, over before RIGHT could be pressed | No repeat while the condition lasts | Tilt repeats every 2 s, temperature/humidity every 10 s, until silenced or cleared (`ca4c66c`) | P-10 |
| 4 | F-02 | Grafana showed a false OFFLINE for 24 s after the broker restart | Broker redelivered the old LWT (QoS 1); LWT has no device time, so it was stamped after the newer online status | Ingest drops repeated offline notices and keeps connectivity order (`ff4c279`) | F-02 re-run |
| 5 | F-03 | 7 telemetry records lost when the bridge was killed | Records were dequeued on send, and the clean session means nothing is resent | Keep telemetry/events until PUBACK and requeue them on link loss (`f174ccf`) | F-03 re-run, S-01 run 2 |
