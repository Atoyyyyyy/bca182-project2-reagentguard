# Verification matrix — ReagentGuard

Fill in **Observed** and **Result** while testing on the actual board. Put each piece of evidence (log, CSV,
screenshot, photo) in `tests/results/` and name it in the Evidence column.
Handout categories: onboard peripherals, FreeRTOS behaviour, telemetry/persistence, remote command, failure/recovery, sustained run.

## 1. Build and platform
| ID | Test / condition | Expected | Observed | Result | Evidence |
|---|---|---|---|---|---|
| B-01 | `pio run` in `firmware/` | `SUCCESS`, RAM ≈ 57 %, Flash ≈ 6 % | | | screenshot |
| B-02 | `pio run -t upload` (ST-LINK) | `Verified OK`, board restarts | | | screenshot |
| B-03 | Boot log | `SYSCLK 168000000 Hz (HSE 8 MHz + PLL)`, reset cause, boot_id | | | serial log |

## 2. Onboard peripherals
| ID | Test / condition | Expected | Observed | Result | Evidence |
|---|---|---|---|---|---|
| P-01 | I2C2 scan at boot | `0x1E` (AP3216C) and `0x68` (ICM-20608) present | | | serial log |
| P-02 | ICM WHO_AM_I | `0xAF` | | | serial log |
| P-03 | AHT21: board at rest, then warm finger on the sensor 20 s | T and RH rise; returns after release; TEMP_HIGH event if > 32 °C | | | Grafana + log |
| P-04 | AP3216C light: phone torch over the sensor ≥ 3 s, then off | lux > 10 → DOOR_OPEN event; back below → DOOR_CLOSED | | | Grafana |
| P-05 | AP3216C proximity: palm over the sensor (~1 cm), 3× | proximity > 150 each time; ACCESS event | | | Grafana |
| P-06 | ICM: board flat | accel z ≈ 1.0 g, x,y ≈ 0 | | | telemetry |
| P-07 | ICM: tap the board firmly | SHOCK event, peak_g > 0.5, alarm beep (armed) | | | log + video |
| P-08 | ICM: tilt > 15° for 3 s, then back | TILT then TILT_CLEAR events | | | log |
| P-09 | LEFT button 4× | indicator OFF → ON → BLINK → AUTO, click each, owner LOCAL | | | video + log |
| P-10 | Hold the board tilted (alarm repeats every 2 s), press RIGHT | beeping stops and stays off while still tilted | | | video |
| P-11 | UP | alarm DISARMED/ARMED toggles (log) | | | log |
| P-12 | DOWN long-press 3 s, then release | `LOCAL override ended (DOWN long-press)` → AUTO; release does **not** also re-capture the tilt rest vector | | | log |
| P-13 | Pins documented (PRD §3.5) | each used pin confirmed by an observed effect | | | PRD §3.5 table |

## 3. FreeRTOS task behaviour
| ID | Test / condition | Expected | Observed | Result | Evidence |
|---|---|---|---|---|---|
| R-01 | Health line every 30 s | all 5 tasks report stack headroom > 20 %; heap min stable | | | log |
| R-02 | Sensor period | `rec #n` lines 5.000 s apart (log timestamps) | | | log |
| R-03 | Concurrency | tap/press buttons while telemetry is publishing: LED/buzzer react instantly, no telemetry gap | | | video + Grafana |
| R-04 | Watchdog | no unexpected resets (reset cause stays POR/PIN) during the 30-min run | | | Grafana health |

## 4. Telemetry and persistence
| ID | Test / condition | Expected | Observed | Result | Evidence |
|---|---|---|---|---|---|
| T-01 | Telemetry in broker | message every 5 s on `bca182/<gid>/telemetry` (MQTT Explorer) | | | screenshot |
| T-02 | Same record in InfluxDB | Data Explorer shows env/light/motion/device points, ts_source=device | | | screenshot |
| T-03 | Grafana | all panels show data, units, legends, time picker works | | | screenshot |
| T-04 | Timestamp plausibility | `skew_ms` small (< 1000 ms) | | | Influx query |

## 5. Remote command (≥ 2 valid + rejections)
| ID | Test / condition | Expected | Observed | Result | Evidence |
|---|---|---|---|---|---|
| C-01 | `indicator BLINK --blink-ms 250` | blue LED blinks; ack accepted, actual indicator BLINK, owner REMOTE | | | ack JSON + video |
| C-02 | `buzzer BEEP --duration-ms 500` | 0.5 s beep; ack accepted | | | ack + video (audio) |
| C-03 | `alarm false` then tap | no alarm beep on SHOCK; ack accepted | | | ack + log |
| C-04 | `negative` suite | every case rejected with the expected reason, outputs unchanged | | | `negative_*.csv` |
| C-05 | Press LEFT, then `indicator ON` within 60 s | rejected LOCAL_OVERRIDE; `indicator OFF` still accepted | | | ack JSON |
| C-06 | Retained command (`raw indicator '<json>' --retain`) | rejected RETAINED | | | ack JSON |
| C-07 | Latency `trials -n 10` | min / median / max RTT reported | | | `latency_*.csv` |

## 6. Failure and recovery
| ID | Test / condition | Expected | Observed | Result | Evidence |
|---|---|---|---|---|---|
| F-01 | `docker compose stop mosquitto` 60 s | board log "offline: retry…", LED red heartbeat, sensing continues, queue grows ≤ 60; Grafana Device = OFFLINE | | | log + screenshot |
| F-02 | `docker compose start mosquitto` | reconnect without reflash; backlog flushed (seq continuous) | | | log + continuity |
| F-03 | Kill the bridge 60 s, restart | LWT offline → online again; board notices within ~35 s (keep-alive); **no telemetry lost** (unacknowledged records resent) | | | Grafana connectivity |
| F-04 | `docker compose stop ingest` 60 s, start | no telemetry lost (persistent session) | | | continuity report |
| F-05 | Buttons while offline | LED/buzzer still respond locally | | | video |

## 7. Sustained run (≥ 30 min)
| ID | Test / condition | Expected | Observed | Result | Evidence |
|---|---|---|---|---|---|
| S-01 | 30 min continuous, then `continuity_report.py --minutes 30` | expected 360, received ≈ 360, 0 resets | | | `continuity_*.md` |
| S-02 | Health lines across the run | heap min and stack headroom stable, no faults | | | serial log |

## 8. Known limitations (justified exclusions)
| Item | Reason |
|---|---|
| RW007 onboard Wi-Fi not used | SPI-only NIC on this board → needs lwIP + RW007 driver port (2–3 weeks, PRD §6). MQTT runs on the board over a serial link instead |
| RTC not used for timestamps | No CR1220 cell fitted (time lost at power-off); time comes from the `/time` topic instead |
| LCD, LED matrix, IR, SPI flash, microSD | Not required by the scenario / time constraints; inventoried in PRD §3 |
| Transport security | Plain MQTT on a private network with per-account passwords + ACL; no TLS |
