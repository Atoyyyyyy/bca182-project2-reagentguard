# ReagentGuard: Logging, Monitoring, and Controlling on the RT-Spark STM32F407

**BCA182 Embedded Systems Programming, Project 2: laboratory report**

| | |
|---|---|
| Group ID | `reagentguard` |
| Members | Renato G. Beroy, Sherie Grace L. Lupoz, Mary Grace V. Soronio |
| Instructor | Asst. Prof. Paul Rodolf P. Castor, M.Sc. |
| Board | RT-Spark (Spark-1) HW V1.1, STM32F407ZGT6 |
| Firmware stack | STM32Cube HAL + FreeRTOS 10.3.1 + PlatformIO (`framework = stm32cube`). No Arduino |
| Repository | `https://github.com/Atoyyyyyy/bca182-project2-reagentguard` |
| Tests run | 2026-12-14, on the real board |
| Submitted | 2026-12-15 |

---

## Summary

ReagentGuard turns the RT-Spark board into a monitor for a laboratory reagent cabinet.

**What it senses.** The board reads all three onboard sensors:
- AHT21: temperature and humidity
- AP3216C: light and proximity
- ICM-20608: acceleration and rotation

It uses them to detect storage-limit violations, cabinet door openings, hands at the entrance, and shocks or tilts.

**What it publishes.** Five FreeRTOS tasks sample the sensors, drive the LED and buzzer, handle four buttons, and run an MQTT client (coreMQTT) on the board. Every 5 s the board publishes an aggregated telemetry record, plus events, status and command acknowledgments. A Python ingestion service validates the messages and writes them to InfluxDB. A Grafana dashboard shows current and historical conditions, connectivity, commanded vs actual state, and four alert rules.

**What it accepts.** Three remote commands change onboard outputs: indicator mode, buzzer, and alarm arm/disarm. Each command passes 11 validation checks and is answered with an acknowledgment that reports the state read back from the hardware. A button press takes local priority for 60 s.

**Results** (all on the real board):

| Test | Result |
|---|---|
| 30-minute runs | Two runs, 360 of 360 telemetry records each, 0 gaps, 0 resets |
| Command latency | 10 of 10 trials accepted, median round trip 76.6 ms |
| Invalid commands | 10 of 10 cases rejected with the expected reason |
| Outages | Broker, ingestion service and serial link each recovered without reflashing and without data loss |
| Verification matrix | 39 of 39 tests passed (§9.1) |

Testing found five defects, and all were fixed and re-tested (§9.7).

**Main limitation.** The onboard RW007 Wi-Fi module is not used. MQTT runs on the board, but its bytes travel over the ST-LINK USB serial port to a byte-pipe bridge on the PC (§2.3, §10).

---

## 1. Application problem and chosen scenario

### 1.1 Problem

Many reagents, specimens and electronic components must be stored within temperature and humidity limits. They should not be exposed to light for long, and must not be knocked over. In a humid tropical climate, relative humidity is often the limiting factor: the room measured 77–84 %RH during our tests.

Cabinets are usually checked by hand, if at all. Nobody knows:
- when the door was left open,
- who reached in,
- whether the cabinet was bumped.

### 1.2 Scenario: ReagentGuard

The board sits on a shelf inside the cabinet. Each sensor answers a different question, so none of them is redundant:

| Sensor (fitted part) | Measures | Why it matters in a reagent cabinet | Event → local feedback → remote action |
|---|---|---|---|
| AHT21 (handout: AHT10) | Temperature (°C), relative humidity (%RH) | Reagents degrade outside their storage limits | `TEMP_HIGH` / `RH_HIGH` → warning chirp every 10 s, LED alarm pattern → Grafana alert |
| AP3216C, light channel | Ambient light (lux) | A closed cabinet is dark, so a rise in light means the door is open (an access event, and light exposure for light-sensitive reagents) | `DOOR_OPEN` → red LED. Open > 60 s → reminder beep every 10 s. Remote: silence |
| AP3216C, proximity channel | Proximity (counts) | A hand at the cabinet entrance means someone is reaching in | `ACCESS` event logged |
| ICM-20608-G | 3-axis acceleration (g), 3-axis rotation (°/s) | Shock (cabinet bumped, bottles knocked over, earth tremor) and tilt (cabinet or shelf displaced) | `SHOCK` / `TILT` → alarm beeps if armed → Grafana alert. Remote: arm/disarm |

**Remote control** (from an authorized operator):
- indicator mode: OFF, ON, BLINK or AUTO
- buzzer: BEEP, SILENCE or LOCATE
- alarm: armed or disarmed

**Local control** (the four buttons):
- cycle the indicator mode
- silence the alarm
- arm or disarm the alarm
- re-capture the tilt reference

A button press takes priority over remote commands for 60 s (§8).

### 1.3 Operating thresholds

These were calibrated on the real board on 2026-12-14. All are set in `firmware/include/app_config.h`.

| Parameter | Value | How it was chosen |
|---|---|---|
| `TEMP_HIGH_C` | 32.0 °C (hysteresis 0.5 °C) | Room baseline was 29.4–30.5 °C, so the planned 30 °C would alarm all the time |
| `RH_HIGH_PCT` | 90 %RH (hysteresis 2 %RH) | Room baseline was 77–84 %RH (tropical), so the planned 70 %RH would alarm all the time |
| `DOOR_OPEN_LUX` | 10 lux, 2 consecutive 1 s samples | Measured: room light at the sensor 0.3–0.7 lux, phone torch 19.7–87 lux |
| `PROX_NEAR` | 150 counts, 2 consecutive samples | Measured: idle 0–10, hand at 2–3 cm ≈ 20, fingertip or palm on the sensor 189–1023 |
| `SHOCK_G` | 0.5 g deviation from the rest magnitude, 2 s lockout | Evaluated on every 20 ms motion sample |
| `TILT_DEG` / clear | 15° for 2 s / below 12° | Measured from a rest vector captured at boot or with the DOWN button |
| `LOCAL_HOLD_S` | 60 s | Local override time after a button press |

---

## 2. System architecture

### 2.1 End-to-end data and control flow

```mermaid
flowchart LR
  subgraph BOARD["RT-Spark STM32F407ZGT6, FreeRTOS"]
    direction TB
    AHT["AHT21<br/>temp, RH"] --> SEN["SensorTask"]
    APS["AP3216C<br/>light, proximity"] --> SEN
    ICM["ICM-20608-G<br/>accel, gyro"] --> MOT["MotionTask"]
    MOT --> SEN
    BTN["4 buttons"] --> CTL["ControlTask"]
    SEN --> CTL
    MOT --> CTL
    CTL --> OUT["Red/blue LED<br/>buzzer"]
    SEN --> COM["CommTask<br/>coreMQTT client"]
    CTL <--> COM
  end
  COM <-->|"MQTT bytes over USART1<br/>(ST-LINK USB virtual COM)"| BR["bridge/serial_link.py<br/>byte pipe on the PC"]
  BR <-->|"TCP 1883"| MQ["Mosquitto 2.0<br/>passwords + ACL"]
  MQ -->|"bca182/reagentguard/#"| ING["Ingestion service<br/>validate, timestamp, map"]
  ING -->|"time every 30 s"| MQ
  ING --> DB[("InfluxDB 2.7<br/>bucket bca182")]
  DB --> GR["Grafana 11.3<br/>dashboard + 4 alert rules"]
  OP["Operator client<br/>tools/cmd_client.py<br/>or any MQTT client"] -->|"cmd/indicator, cmd/buzzer, cmd/alarm"| MQ
  MQ -->|"ack"| OP
```

**Control path.** Commands never go through Grafana:

```
operator → broker (cmd/+) → CommTask → ControlTask → LED/buzzer → read back → ack → broker → operator and ingestion
```

Grafana only visualizes; the broker only transports. Neither is used as a database or a command path.

### 2.2 Deployment

The four backend services (Mosquitto, InfluxDB, Grafana, ingestion) run in **Docker Compose** on a laptop (`backend/docker-compose.yml`). Their configuration is provisioned from the repository: the broker ACL, the InfluxDB data source, the dashboard JSON and the alert rules. Secrets live only in the git-ignored `backend/.env`, which `tools/make_secrets.py` generates from a template with random passwords.

### 2.3 Why the MQTT link is a serial bridge

The RT-Spark's RW007 Wi-Fi module is wired to **SPI2** (schematic sheet 10). In SPI mode it is a raw network card, so the STM32 would have to run its own TCP/IP stack (lwIP) plus a port of RT-Thread's RW007 SPI driver.

The simpler AT-command mode is not reachable: the module's UART pins land on PB13/PC3, which have no USART function. We estimated the port at 2–3 weeks, which did not fit the deadline. We kept everything else as the handout requires:

| What | How it works in ReagentGuard |
|---|---|
| **The board is the MQTT client** | coreMQTT runs on the STM32 and handles CONNECT with credentials, the Last Will, SUBSCRIBE, QoS 1, keep-alive, and reconnect with backoff |
| **Only the physical link differs** | `firmware/src/link.c` implements coreMQTT's `TransportInterface_t` over USART1 with a small framing protocol: `~O` open, `~C` connected, `~U` up, `~D` down, `~M` base64 data |
| **The bridge is a dumb pipe** | `bridge/serial_link.py` forwards bytes between the serial port and the broker's TCP port, like a modem. It does not parse or create MQTT packets |
| **Wi-Fi can be added later** | An RW007 + lwIP socket transport would replace only `link.c`. No task, topic or payload changes |

---

## 3. Board and component inventory

Pin assignments come from the official RT-Spark HW1.1 schematic (`docs/RT-Spark_schematic_HW1.1.pdf`) and the RT-Thread BSP. Every pin we use was then confirmed on the real board by an observed effect (test P-13). The full inventory, with the pins of the modules we did not use, is in `docs/PRD.md` §3.

![RT-Spark board, annotated](../../img/board_annotated.jpg)

*Figure 1. The RT-Spark board used in this project, with the parts the firmware uses (colour = role). The AHT21 and AP3216C positions were confirmed with breath and fingertip tests. The ICM-20608 position is taken from the X/Y/Z axis mark printed next to it.*

### 3.1 Fitted modules: use, evidence, and limitations

| Component | Interface | Pins | Project use | Evidence (on the real board) or limitation |
|---|---|---|---|---|
| **AHT21** temp/RH (the handout says AHT10; the schematic and board carry an AHT21 at the same address) | Software (bit-banged) I2C, addr 0x38. PE0/PE1 have no hardware-I2C function | SCL PE0, SDA PE1 | Cabinet temperature and RH every 2 s | Status 0x18 (calibrated) at boot. Breath test: RH 79 → 100 %, `RH_HIGH` at 90.37 % (P-03) |
| **AP3216C** light/proximity | Hardware I2C2, addr 0x1E (shared bus) | SCL PF1, SDA PF0 | Door open (light), hand at entrance (proximity), every 1 s | Found in the I2C2 scan. Torch: `DOOR_OPEN` 87.5 lux / `DOOR_CLOSED` 0.4 lux, repeated 4×. Proximity `ACCESS` 1023 counts, 3 of 3 attempts (P-04, P-05) |
| **ICM-20608-G** accel/gyro | Hardware I2C2, addr 0x68 (shared bus) | SCL PF1, SDA PF0 | Shock and tilt at 50 Hz, ±4 g, ±2000 °/s | `WHO_AM_I = 0xAF`. At rest (−0.04, 0.05, 1.04) g. Tap: `SHOCK` 0.545–0.77 g. Tilt: `TILT` 41.4° → `TILT_CLEAR` (P-02, P-06–P-08) |
| **Buttons** UP/DOWN/LEFT/RIGHT | GPIO, active-low, EXTI falling edge | PC5 / PC1 / PC0 / PC4 | Local input (§8.2) | All four logged with their actions (P-09–P-12) |
| **User LED** D4 (red/blue pair) | GPIO, active-low | Red PF12, Blue PF11 | Status and command indicator | Seen by eye in every mode. Output register read with the debugger (C-01). The schematic and firmware call PF11 "blue", but on this board that channel glows yellow-green (Figure 12f) |
| **Buzzer** (active) | GPIO, active-high, via an SS8050 transistor | PB0 | Alarms, reminders, remote BEEP/LOCATE | Heard on remote BEEP (C-02) and on alarms (P-07, P-10) |
| **ST-LINK/V2-1** (on board) | SWD + USART1 virtual COM port, 115200 baud | PA13/PA14, PA9/PA10 | Flashing, serial diagnostics, and the MQTT byte link | `Verified OK` upload. Every log in `tests/results/` came through it |
| **Clocks** | HSE 8 MHz crystal, PLL | PH0/PH1 | SYSCLK 168 MHz | Boot log: `SYSCLK 168000000 Hz (HSE 8 MHz + PLL)` |
| **RW007 Wi-Fi** | SPI2 (raw-frame mode only) | PB13, PC2, PC3, PF10, PG11, PG15 | Not used | Limitation (§2.3, §10) |
| **LCD** 240×240 | 8-bit FSMC parallel | PD/PE data bus, CS PG10 | Not used | Not integrated in the time available (§10) |
| **LED matrix** (19 × SK6805 RGB) | Timer PWM + DMA | PA7 (data), PF2 (enable) | Not used | Not integrated (§10) |
| **IR receiver** | GPIO / timer capture | PF8 | Not used | No IR remote available. Not integrated (§10) |
| **SPI flash** W25Q128 | SPI2 (shared with RW007) | PB12 (CS) | Not used | Not integrated (§10) |
| **microSD** slot | SDIO 4-bit | PC8–PC12, PD2 | Not used | Not integrated (§10) |
| **RTC** + LSE 32.768 kHz | Internal RTC, VBAT from a CR1220 holder | PC14/PC15 | Not used for timestamps | The coin-cell holder is empty, so the RTC would lose time at every power-off. Time comes from the `/time` topic instead (§6.3) |
| USB-device port, RS485, CAN, audio codec, PMOD1/2 | Various | See PRD §3.4 | Not used | Not needed by the scenario |

### 3.2 I2C2 bus scan

At boot the firmware scans I2C2 and logs `I2C2 scan: 0x10 0x1E 0x68`:
- **0x1E** and **0x68** are the AP3216C and the ICM-20608.
- **0x10** also answers. The schematic puts the audio codec's control port on the same bus, so it is most likely the codec, but we did not identify the part (**TO VERIFY**). The application does not use it. It matters only because it shares the bus, which is one reason I2C2 is protected by a mutex (§4.3).

---

## 4. FreeRTOS firmware design

### 4.1 Build configuration

| Item | Value |
|---|---|
| PlatformIO | `platform = ststm32@20.0.0`, `framework = stm32cube`, `upload_protocol = stlink` |
| Board manifest | `black_f407zg`. PlatformIO has no RT-Spark board, but this manifest has the identical MCU (STM32F407ZGT6, 1 MB flash, 128 KB main SRAM) with the same startup file and linker script. Board-specific settings (HSE = 8 MHz in `stm32f4xx_hal_conf.h`, pin map in `board.h`) are in the project |
| FreeRTOS | V10.3.1 kernel, `GCC/ARM_CM4F` port, `heap_4`, vendored in `firmware/lib/FreeRTOS` |
| Key `FreeRTOSConfig.h` settings | 1000 Hz tick, 7 priorities, 64 KB heap, stack-overflow check method 2, malloc-failed hook, mutexes, trace facility, max syscall interrupt priority 5 |
| HAL time base | TIM6, because FreeRTOS owns SysTick |
| Libraries | coreMQTT v2.3.1, coreJSON v3.3.0 (no `malloc`) |
| Final build | `SUCCESS`, no warnings. RAM 58.4 % (76,576 B), Flash 5.7 % (59,896 B) |

![pio run](../../tests/results/screenshots/07_pio_build.png)

*Figure 2. `pio run` on 2026-12-15: `framework: stm32cube`, coreJSON, coreMQTT and FreeRTOS in the dependency graph, RAM 58.4 %, Flash 5.7 %, `SUCCESS`.*

![pio run -t upload](../../tests/results/screenshots/08_pio_upload.png)

*Figure 3. `pio run -t upload` over the on-board ST-LINK: `Verified OK`, `SUCCESS`. The package list shows the upload tools that the ststm32 platform installs (two have "arduino" in their package names). The firmware itself is built with `framework = stm32cube` (Figure 2).*

### 4.2 Task set

| Task | Priority | Period / trigger | Stack (words) | Least free stack measured | Responsibility |
|---|---|---|---|---|---|
| **ControlTask** | 5 (highest) | Task notification + queue, wakes at least every 10 ms for LED/buzzer pattern timing | 512 | 258 (50 %) | Owns **all** outputs, debounces buttons, validates commands (semantic checks), applies the priority rule, reads back the actual state, builds acks and status |
| **MotionTask** | 4 | `vTaskDelayUntil` 20 ms (50 Hz) | 512 | 282 (55 %) | Reads the ICM-20608. Computes vibration RMS, peak, tilt and gyro magnitude over 1 s windows. Detects `SHOCK` and `TILT` |
| **SensorTask** | 3 | `vTaskDelayUntil` 1000 ms | 640 | 322 (50 %) | AP3216C every 1 s, AHT21 every 2 s. Door, access and threshold events. Builds one aggregated telemetry record every 5 s |
| **CommTask** | 2 | MQTT process loop | 1024 | 764 (75 %) | coreMQTT session: connect, subscribe, publish, reconnect with 1–30 s backoff. Passes each received command (topic, payload, retain flag) to ControlTask. Resends unacknowledged messages |
| **HealthTask** | 1 (lowest) | 1000 ms | 512 | 322 (63 %) | Feeds the independent watchdog only if every task has checked in recently. Reports heap and stack every 30 s |
| Timer service | 6 | — | — | — | 60 s local-override timer |

**Why these priorities:**
- **ControlTask is highest** because a person is waiting for the LED or buzzer, and its work is short.
- **MotionTask is next** because a 50 Hz sampling period is sensitive to jitter.
- **CommTask is deliberately below both sensor tasks**, so slow network I/O or a reconnect storm can never starve sensing. This is the handout's "reconnect without permanently blocking sensing".
- **HealthTask is lowest**, so a task that hogs the CPU stops the watchdog feed and causes a reset.

### 4.3 Inter-task communication and synchronization

```mermaid
flowchart LR
  ISR["Button EXTI ISR"] -- "task notification<br/>(bit per button)" --> CTL
  MOT["MotionTask"] -- "qMotionWin (8)<br/>1 s motion statistics" --> SEN["SensorTask"]
  MOT -- "qControlIn<br/>SHOCK, TILT events" --> CTL["ControlTask"]
  SEN -- "qControlIn<br/>DOOR, ACCESS, TEMP/RH events" --> CTL
  SEN -- "qTelemetry (60)<br/>5 s records" --> COM["CommTask"]
  COM -- "qControlIn (8)<br/>commands" --> CTL
  CTL -- "qOutbound (10)<br/>acks, events, status" --> COM
  CTL -- "mbOutputState<br/>mailbox (overwrite)" --> COM
  COM -- "egNet event group<br/>LINK_UP, MQTT_UP, TIME_OK" --> CTL
  TMR["Local-override<br/>software timer"] -- "notification" --> CTL
  MTX{{"mtxI2C2<br/>mutex"}} -.- SEN
  MTX -.- MOT
```

| Object | Type | Between | Why this mechanism |
|---|---|---|---|
| `qTelemetry` (60 records) | Queue | Sensor → Comm | Decouples sensing from the network. Holds 5 min of records while offline. When full, the oldest record is dropped and a `dropped` counter is published |
| `qMotionWin` (8) | Queue | Motion → Sensor | Moves one 1 s motion summary into the 5 s telemetry record without shared variables |
| `qControlIn` (8) | Queue | Comm, Sensor, Motion → Control | All inputs reach the output owner through one serialized path, so there are no races on the LED/buzzer |
| `qOutbound` (10) | Queue | Control → Comm | Acks, events and status changes are published by the only task that talks to the broker |
| `mbOutputState` | Length-1 queue used as a mailbox (`xQueueOverwrite`) | Control → Comm | Only the latest actual/requested state matters for status messages |
| `mtxI2C2` | Mutex (priority inheritance) | Sensor ↔ Motion | AP3216C and ICM-20608 share hardware I2C2. Priority inheritance stops the higher-priority MotionTask waiting on a pre-empted SensorTask |
| UART TX mutex + stream buffers | Mutex, stream buffers | All tasks → USART1 | Log lines and link frames never interleave. The UART interrupt fills and drains the stream buffers |
| `egNet` | Event group | Comm → Control | Network state bits drive the AUTO LED pattern without polling CommTask |
| Button bits | Direct-to-task notification from the ISR | EXTI ISR → Control | Cheapest ISR-to-task signal. Debouncing happens in the task, not the ISR |
| Local-override timer | Software timer | Timer service → Control | 60 s expiry of the LOCAL owner without a busy wait |

The AHT21 has its own software-I2C bus, and SensorTask is its only user, so it needs no mutex.

### 4.4 Timing: configured vs measured

| Signal | Configured | Measured on the board |
|---|---|---|
| Light and proximity | 1 s (`vTaskDelayUntil`) | Not logged per sample. Every 5th cycle produces a telemetry record, and those records are 5.000 s apart (below) |
| Temperature and RH | 2 s | Every 2nd sensor cycle. That cycle waits 80 ms (`vTaskDelay`) for the AHT21 conversion, so log lines alternate 4.919 / 5.081 s |
| Motion | 20 ms (50 Hz) | Shock and tilt events detected within one sample (P-07, P-08) |
| Telemetry record | 5 s | 359 intervals, mean 5.0002 s. Device timestamps exactly 5.000 s apart (R-02) |
| Status heartbeat | 30 s and on every change | Seen in the logs and in the Connectivity panel |
| Backlog flush after reconnect | ≤ 5 messages/s | 13-record backlog flushed after the broker outage (F-02) |

### 4.5 Startup and default state

1. HAL init, clock configuration (HSE → PLL 168 MHz, or HSI with a fault bit if the HSE fails), UART, reset cause printed.
2. All outputs are driven **off**: LED off, buzzer off.
3. Each sensor's init result is checked. A failed sensor reports `sensor_ok=false`, the system continues in degraded mode, and the sensor is retried every 30 s.
4. Queues, mutexes, event groups and tasks are created, then the scheduler starts.
5. ControlTask starts in **AUTO** with the alarm **armed** and the buzzer silent. A retained command is rejected (`RETAINED`), so a stale command can never re-actuate an output after a reset or reconnect (test C-06).

### 4.6 Error handling

| Fault | Detection | Response |
|---|---|---|
| Sensor init or read error | HAL status, ID register, CRC (AHT21), plausibility range | Sample skipped and marked invalid. Field published as `null`, never a repeated old value |
| Queue full while offline | `xQueueSend` fails | Drop oldest, increment `dropped` (published) |
| Broker, link or bridge failure | coreMQTT return codes, keep-alive (30 s), link-down frame | Backoff 1, 2, 4, 8, 16, 30 s. Sensing and local control continue |
| Messages in flight when the link drops | PUBACK not received | Up to 8 telemetry records and events are kept until PUBACK, then put back at the queue front and resent (defect 5, §9.7) |
| Invalid command | 11-step validation (§5.4) | Rejected with a reason in the ack. Outputs unchanged |
| Hung task | A task stops checking in with HealthTask | Watchdog not fed → IWDG reset (~12 s). `reset_cause` reported in the next status |
| Stack overflow, malloc failure, assert | FreeRTOS hooks, `configASSERT` | Logged on serial with file/line or task name. The assert hook found defect 1 (§9.7) |

### 4.7 Connection state machine (CommTask)

```mermaid
stateDiagram-v2
  [*] --> LINK_OPEN
  LINK_OPEN --> MQTT_CONNECT: bridge reports TCP connected (~C)
  LINK_OPEN --> BACKOFF: no answer
  MQTT_CONNECT --> ONLINE: CONNACK, subscribed, status online published
  MQTT_CONNECT --> BACKOFF: refused or timeout
  ONLINE --> BACKOFF: keep-alive timeout, link down (~D), or send error
  BACKOFF --> LINK_OPEN: wait 1, 2, 4, 8, 16, 30 s
  note right of ONLINE
    On every (re)connect: re-subscribe, publish retained online status,
    resend unacknowledged messages, flush the backlog at no more than 5 msg/s
  end note
```

---

## 5. MQTT topics and payloads

### 5.1 Topics

All topics start with `bca182/reagentguard/`. The group ID keeps them separate from other groups. All messages are JSON with a schema version field `v = 1`.

| Topic | Direction | QoS | Retain | Content |
|---|---|---|---|---|
| `telemetry` | board → cloud | 1 | no | 5 s aggregated record from all three sensors |
| `event` | board → cloud | 1 | no | `SHOCK`, `TILT`, `TILT_CLEAR`, `DOOR_OPEN`, `DOOR_CLOSED`, `ACCESS`, `TEMP_HIGH`, `RH_HIGH`, `RH_OK`, button actions |
| `status` | board → cloud | 1 | **yes** | online/offline, requested vs actual outputs, owner, reset cause, fault bits. The broker publishes the Last Will (`online:false`) if the board disappears |
| `ack` | board → cloud | 1 | no | Command result with the actual state read back from the hardware |
| `cmd/indicator`, `cmd/buzzer`, `cmd/alarm` | operator → board | 1 | **must not** | Commands (§5.3) |
| `time` | ingestion → board | 0 | no | `{"epoch_ms": …}` every 30 s |

**Why QoS 1.** The broker only queues messages for an offline persistent subscriber (the ingestion service) at QoS ≥ 1. This is what makes the ingestion outage loss-free (test F-04). Duplicates are harmless because `boot_id` + `seq` + timestamp identify every record.

### 5.2 Telemetry: a real message from the board

Captured from the broker at 22:05:48 on 2026-12-14 (`tests/results/telemetry_sample_20261214.json`):

```json
{
  "v": 1, "device_id": "spark-reagentguard-01", "boot_id": 2800600158, "seq": 37,
  "timestamp": 1797257147991, "time_valid": true, "uptime_ms": 185283, "window_ms": 5000,
  "temperature_c": 30.42, "humidity_pct": 77.4,
  "light_lux": 0.6, "proximity": 0, "proximity_max": 3,
  "accel_g": {"x": -0.044, "y": 0.053, "z": 1.039},
  "gyro_dps": {"x": -0.18, "y": -1.16, "z": -0.43},
  "vib_rms_g": 0.0202, "peak_g": 0.025, "tilt_deg": 0.0,
  "door_open": false, "shock_count": 0,
  "sensor_ok": {"aht10": true, "ap3216c": true, "icm20608": true},
  "dropped": 0
}
```

| Field | Meaning |
|---|---|
| `boot_id` | Random number from the hardware RNG at every boot. Together with `seq` (+1 per record), it lets the ingestion side detect gaps, duplicates and resets |
| `timestamp` | Device time at the end of the 5 s window (ms since epoch, UTC). Only meaningful when `time_valid` is true |
| Sensor values | Window means (temperature, RH, light), last value and window maximum (proximity), last raw sample plus derived values (motion) |

![MQTT viewer](../../tests/results/screenshots/09_mqtt_viewer.png)

*Figure 4. Live MQTT traffic at 09:34 on 2026-12-15, seen with `tools/mqtt_view.py` (operator account): telemetry (white), a valid `buzzer BEEP` command (cyan) answered with `accepted` and actual buzzer `BEEP` (green), and an invalid indicator mode `PURPLE` answered with `rejected` / `UNKNOWN_VALUE` (red). The status message after the first ack shows `reason: change`.*

### 5.3 Commands and acknowledgments

Every command carries `v`, a unique `cmd_id` (1–32 characters) and the target `device_id`.

| Command | Body | Allowed values | Effect |
|---|---|---|---|
| `cmd/indicator` | `mode`, optional `blink_ms` | `OFF`, `ON`, `BLINK` (`blink_ms` 100–2000), `AUTO` | Sets the LED mode. `AUTO` hands the LED back to status display |
| `cmd/buzzer` | `action`, `duration_ms` for `BEEP` | `BEEP` (50–2000 ms), `SILENCE`, `LOCATE` (3 chirps) | One beep, stop all alarms and reminders, or a find-me pattern |
| `cmd/alarm` | `armed` | `true` / `false` | Enables or disables alarm beeps for shock, tilt, temperature, RH and door reminders |

Example command and the board's answer (test C-01):

```json
{"v": 1, "cmd_id": "c-0007", "device_id": "spark-reagentguard-01", "mode": "BLINK", "blink_ms": 250}
```

The ack reported `result: accepted`, `apply_ms: 0`, and the **actual** state `indicator=BLINK, led_blue=on, buzzer=OFF, alarm_armed=true, owner=REMOTE`. The round trip was 80 ms.

The ack's `actual` object is read back from ControlTask's output driver after the command is applied, not copied from the request. Requested and actual state are kept separately, and both appear in every status message and on the dashboard.

### 5.4 Validation pipeline (first failure wins)

CommTask only identifies the command topic and copies the payload and the MQTT retain flag into `qControlIn`. ControlTask runs every check, in this order:

| Step | Check | Reject code |
|---|---|---|
| 1 | Payload ≤ 256 bytes | `PAYLOAD_TOO_LARGE` |
| 2 | MQTT retain flag is 0 (stale commands must not actuate) | `RETAINED` |
| 3 | Valid JSON | `MALFORMED_JSON` |
| 4 | `v == 1`, `cmd_id` present and well-formed | `BAD_VERSION` / `MISSING_FIELD` |
| 5 | Known command topic | `UNKNOWN_COMMAND` |
| 6 | `device_id` matches this board | `WRONG_DEVICE` |
| 7 | Required fields with correct types, no unknown keys | `MISSING_FIELD` / `BAD_TYPE` / `UNKNOWN_FIELD` |
| 8 | Enum values and numeric ranges | `UNKNOWN_VALUE` / `OUT_OF_RANGE` |
| 9 | `cmd_id` not among the last 16 | `DUPLICATE_ID` (not executed again) |
| 10 | At most 5 commands/s and 30/min | `RATE_LIMITED` |
| 11 | Priority rule (§8.1) | `LOCAL_OVERRIDE` |

Every rejection is acknowledged with its reason, logged on serial, and **leaves the outputs unchanged**.

### 5.5 Broker security

- Mosquitto requires a username and password. Anonymous access is off.
- There are three accounts, and the ACL (`backend/mosquitto/config/acl.template`) restricts each one:

| Account | May publish | May subscribe |
|---|---|---|
| Board | `telemetry`, `event`, `status`, `ack` | `cmd/#`, `time` |
| Ingestion | `time` | everything under the group |
| Operator | `cmd/#` | everything under the group |

- Passwords are generated per installation and never committed. The repository only contains templates with placeholders (`backend/.env.example`, `firmware/include/secrets.example.h`).
- The broker is not exposed to the internet. There is no TLS (§10).

---

## 6. InfluxDB schema, timestamps, and signal traceability

### 6.1 Schema (bucket `bca182`)

| Measurement | Tags | Fields (type, unit) | From topic |
|---|---|---|---|
| `env` | `device_id`, `group_id`, `ts_source` | `temperature_c` (float, °C), `humidity_pct` (float, %RH) | telemetry |
| `light` | same | `light_lux` (float, lux), `proximity`, `proximity_max` (int, counts), `door_open` (bool) | telemetry |
| `motion` | same | `ax_g`, `ay_g`, `az_g` (float, g), `gx_dps`, `gy_dps`, `gz_dps` (float, °/s), `vib_rms_g`, `peak_g` (float, g), `tilt_deg` (float, °), `shock_count` (int) | telemetry |
| `device` | same | `seq`, `boot_id`, `uptime_ms`, `dropped` (int), `aht10_ok`, `ap3216c_ok`, `icm20608_ok` (bool), `rx_ms`, `dev_ts_ms`, `skew_ms` (int, ms) | telemetry |
| `event` | `device_id`, `group_id`, `type`, `ts_source` | `value` (float), `unit` (string), `seq` (int) | event |
| `connectivity` | `device_id`, `group_id` | `online` (0/1), `reason`, `reset_cause` (string), `fault_bits`, `uptime_s` (int) | status, LWT |
| `control_state` | `device_id`, `group_id` | `indicator_req`, `indicator_act`, `buzzer_act`, `owner`, `source` (string), `alarm_armed_req`, `alarm_armed_act` (bool) | status |
| `command` | `device_id`, `group_id`, `command`, `result`, `reason` | `cmd_id`, `requested`, `actual_indicator`, `actual_buzzer`, `actual_owner` (string), `actual_alarm_armed` (bool), `apply_ms` (int) | ack |
| `ingest_health` | `instance` | `rx_total`, `rx_invalid`, `write_ok`, `write_fail`, `buffered` (int) | the ingestion service itself |

Tags are only low-cardinality values. `cmd_id` is a field, so the number of series does not grow with every command.

### 6.2 Signal traceability

| Measured signal | Sensor | Sampled every | Logged every | Timestamp | InfluxDB field |
|---|---|---|---|---|---|
| Temperature | AHT21 | 2 s | 5 s (mean) | Device time at window end | `env.temperature_c` |
| Relative humidity | AHT21 | 2 s | 5 s (mean) | same | `env.humidity_pct` |
| Ambient light | AP3216C | 1 s | 5 s (mean) | same | `light.light_lux` |
| Door state | AP3216C | 1 s (2 consecutive) | 5 s + event | same | `light.door_open`, `event` type `DOOR_OPEN` / `DOOR_CLOSED` |
| Proximity | AP3216C | 1 s | 5 s (last + max) | same | `light.proximity`, `light.proximity_max` |
| Acceleration, rotation | ICM-20608 | 20 ms | 5 s (last sample) | same | `motion.ax_g` … `motion.gz_dps` |
| Vibration, peak, tilt | ICM-20608 (derived) | 20 ms | 5 s | same | `motion.vib_rms_g`, `motion.peak_g`, `motion.tilt_deg` |
| Shock, tilt events | ICM-20608 (derived) | 20 ms | on occurrence | Device time at detection | `event` types `SHOCK`, `TILT`, `TILT_CLEAR` |
| Connectivity | broker / board | on change + 30 s | on change | Device time (status) or receive time (LWT) | `connectivity.online` |

### 6.3 Timestamp policy

1. **Time source.** The board has no RTC battery. The ingestion service therefore publishes `{"epoch_ms": …}` on the `time` topic every 30 s and right after the board comes online. The board stores the offset between this epoch time and its 1 ms FreeRTOS tick, and sets `time_valid`. From then on, `timestamp = tick + offset`.
2. **Point time in InfluxDB.**
   - The device `timestamp` is used when `time_valid` is true and the timestamp is plausible: at most 5 s ahead of, and at most 10 min behind, the receive time. The 10 min allowance covers a backlog flush.
   - Otherwise the server receive time is used.
3. **Recording the choice.** The choice is stored in the `ts_source` tag (`device` or `server`). The difference is stored as `skew_ms` = receive time − device time.

**Measured:** all 720 records of both 30-minute runs used device time. `skew_ms` was 79 / 123 / 234 ms (min / mean / max) in run 1 and 76 / 120 / 163 ms in run 2 (test T-04).

### 6.4 Ingestion service

```mermaid
flowchart TD
  R["MQTT message on bca182/reagentguard/#<br/>(persistent session, QoS 1)"] --> J{"JSON valid and<br/>required fields OK?"}
  J -- "no" --> DL["dead_letter.jsonl<br/>rx_invalid + 1"]
  J -- "yes" --> T["choose timestamp<br/>(6.3)"]
  T --> M["map to measurements<br/>(6.1)"]
  M --> C{"connectivity point:<br/>state change and in order?"}
  C -- "duplicate offline notice" --> SKIP["skip"]
  C -- "yes / not connectivity" --> W{"InfluxDB write OK?"}
  W -- "yes" --> OK["write_ok + 1"]
  W -- "no" --> BUF["bounded buffer, 10 000 points"]
  BUF --> RET["retry with backoff 1-60 s"] --> W
```

| Concern | Behaviour |
|---|---|
| How to start | `docker compose up -d` in `backend/` (service `ingest`, restarts automatically), or `python ingest.py` with the same environment variables |
| Libraries | Python 3, `paho-mqtt` 2.1, `influxdb-client` 1.48 |
| Broker down | Reconnect with 1–60 s backoff. The persistent session (`clean_session=False`, fixed client ID) makes the broker keep QoS 1 messages while ingestion is down |
| InfluxDB down | Points stay in a bounded in-memory buffer (10 000 points) and are retried with backoff |
| Invalid payloads | Written to `backend/ingest/data/dead_letter.jsonl`, counted in `ingest_health` |
| Duplicates | A redelivered message writes an identical point (same series and timestamp), which overwrites itself |
| No fake data | Only board messages are written. No simulated or hand-entered samples are in the bucket shown on the dashboard |

---

## 7. Grafana dashboard and alerts

The dashboard (`BCA182 → ReagentGuard`) and its data source are provisioned from the repository. They are generated by `backend/grafana/build_dashboard.py`, so its thresholds match `app_config.h`. It refreshes every 5 s and has a time picker and a device selector.

| # | Panel | Type | Shows | Handout view |
|---|---|---|---|---|
| 1–2 | Temperature now, Humidity now | Stat | Latest value, coloured at the thresholds | Current condition |
| 3 | Cabinet door | Stat | OPEN / CLOSED | Current condition |
| 4 | Device | Stat | ONLINE / OFFLINE | Current connectivity |
| 5–6 | Seconds since last telemetry, Last telemetry received | Stat | Age of the newest record (green < 10 s, red ≥ 30 s) and its time | Last received data time |
| 7 | Temperature and humidity | Time series, two axes | °C (left) and %RH (right), temperature threshold at 32 °C | Temp & RH over time |
| 8 | Ambient light | Time series | lux with the 10 lux door threshold | Light over time |
| 9 | Proximity | Time series | counts (last and window max) with the 150 threshold | Proximity over time |
| 10 | Motion | Time series | vibration RMS, peak (g), tilt (°), shocks | Movement + events |
| 11 | Recent events | Table | time, type, value, unit | Detected events |
| 12 | Last 10 commands | Table | requested vs actual from acks, result, reason | Commanded vs actual |
| 13 | Indicator: commanded vs actual, and owner | State timeline | requested mode, actual mode, owner AUTO/REMOTE/LOCAL | Commanded vs actual |
| 14 | Connectivity | State timeline | ONLINE / OFFLINE over time | Connectivity |
| 15 | Telemetry continuity | Bars | messages per minute vs the expected 12 | Sustained-run evidence |
| 16 | Device health | Stat | uptime, dropped records, sensor OK flags, last reset cause | Task/sensor health |
| 17 | Active alerts | Alert list | state of the four alert rules | Threshold/event alert |

**Alert rules.** These are Grafana-managed and provisioned from `backend/grafana/provisioning/alerting/reagentguard_alerts.yml`. They are evaluated every 10 s, with one alert instance per device.

| Alert | Fires when | Tested (T-05) |
|---|---|---|
| Device silent (critical) | Newest telemetry is older than 30 s (6 missed records) | Fired 3 times, 32–37 s after the ingestion service was stopped. Cleared 4–8 s after restart, with no telemetry lost |
| Temperature high | Latest temperature > 32 °C for 10 s | Went Pending at 33.07 °C (09:11:00, 2026-12-15) and back to Normal 10 s later: a fingertip kept the sensor above 32 °C for only ~16 s, so the 10 s `for` period was not met. The board's own `TEMP_HIGH` alarm fired |
| Humidity high | Latest RH > 90 %RH for 10 s | Breath on the sensor (2026-12-15): Pending at 09:10:10 (96.8 %), Firing at 09:10:20 (100 %), Normal at 09:13:20 (89.6 %) |
| Shock detected | A `SHOCK` event in the last minute | Fired on both taps and cleared after 1 minute |

No notification channel (e-mail, webhook) is configured. Alerts are shown in Grafana only.

![Dashboard overview](../../tests/results/screenshots/01_dashboard_overview.png)
*Figure 5. Dashboard overview during the first 30-minute run with hands-on tests.*

![Sensor charts](../../tests/results/screenshots/02_sensor_charts.png)
*Figure 6. Controlled changes on every sensor: breath (RH up to 100 %), torch (light), fingertip (proximity), taps and tilts (motion).*

![Events, commands, indicator](../../tests/results/screenshots/03_events_commands_indicator.png)
*Figure 7. Recent events, the last 10 commands (requested vs actual), and the indicator state timeline with owner.*

![Continuity and health](../../tests/results/screenshots/04_continuity_health.png)
*Figure 8. Telemetry continuity (12 messages per minute), connectivity, and device health.*

![Alert firing](../../tests/results/screenshots/05_alerts_firing.png)
*Figure 9. The "device silent" alert firing while the ingestion service was stopped (23:20:50).*

![Humidity alert firing](../../tests/results/screenshots/06_humidity_alert_firing.png)

*Figure 10. The "humidity high" alert firing after a breath on the AHT21 (2026-12-15, 2 min 10 s after it started at 09:10:20).*

![InfluxDB raw records](../../tests/results/screenshots/10_influxdb_raw.png)

*Figure 11. InfluxDB Data Explorer, raw `env` records of the last 15 minutes (View Raw Data on). Each row is one 5 s telemetry record. 180 rows = 15 min × 12 per minute, so none is missing. `_time` is UTC: 01:32:50Z is 09:32:50 local. The same kind of data is in `tests/results/influx_last_points_20261214.csv`.*

---

## 8. Local and remote control logic

### 8.1 Requested vs actual state, and the priority rule

- **Requested state** is the last *accepted* request for each output, with its source (remote, local or auto) and `cmd_id`.
- **Actual state** is what the hardware is doing, read back after the request is applied.
- The two can differ. For example, a remote `ON` rejected during a local override leaves the actual state unchanged.

**Priority rule: "physical presence wins, the safe direction is always allowed".**

1. `indicator OFF`, `buzzer SILENCE` and `alarm false` reduce output, so they are always accepted from any source.
2. Any button press makes the owner **LOCAL** for 60 s. The timer restarts on each press.
3. While LOCAL, remote commands that would raise or change an output (`ON`, `BLINK`, `AUTO`, `BEEP`, `LOCATE`, `alarm true`) are rejected with `LOCAL_OVERRIDE`.
4. LOCAL ends after 60 s without a press, or with a 3 s DOWN long-press. The owner then returns to AUTO.
5. Outside LOCAL, the last accepted remote command wins (owner REMOTE). `mode AUTO` hands control back to the scenario logic.

```mermaid
stateDiagram-v2
  [*] --> AUTO: boot (outputs off, then AUTO)
  AUTO --> REMOTE: remote command accepted
  REMOTE --> REMOTE: newer remote command accepted
  REMOTE --> AUTO: remote mode AUTO
  AUTO --> LOCAL: button press
  REMOTE --> LOCAL: button press
  LOCAL --> LOCAL: button press (60 s restarts)
  LOCAL --> AUTO: 60 s without a press, or DOWN held 3 s
  note right of LOCAL
    Remote raise/change rejected: LOCAL_OVERRIDE
    Remote OFF / SILENCE / disarm accepted
  end note
```

**Verified (C-05).** After a LEFT press, a remote `indicator ON` was rejected with `LOCAL_OVERRIDE`. A remote `indicator OFF` sent right after it was accepted.

### 8.2 Buttons and indicator patterns

| Button | Short press | Long press |
|---|---|---|
| LEFT | Cycle indicator OFF → ON → BLINK → AUTO (owner LOCAL) | — |
| RIGHT | Silence the alarm and the door reminder (LOCAL) | — |
| UP | Toggle alarm armed / disarmed (LOCAL) | — |
| DOWN | Re-capture the tilt rest position | 3 s: end LOCAL → AUTO |

A new press is only accepted after the button has been released for 50 ms. This rejects contact bounce on release (defect 2).

| AUTO LED pattern | Meaning |
|---|---|
| Blue 100 ms flash every 2 s | Online, all OK |
| Red flash every 2 s | Offline (sensing continues) |
| Red solid | Door open |
| Red fast blink | Alarm: temperature/RH high, tilt, or recent shock |

"Blue" is the schematic and firmware name of the PF11 channel of D4. On this board that channel glows yellow-green (Figure 12f).

| Buzzer pattern | Meaning |
|---|---|
| 3 × 200 ms bursts | Shock or tilt (if armed). Repeats every 2 s while still tilted, until RIGHT or remote SILENCE |
| 2 × 60 ms chirps | Temperature or RH high (if armed). Repeats every 10 s until silenced or back below the hysteresis band |
| Reminder beep every 10 s | Door open longer than 60 s, until RIGHT or remote SILENCE |

### 8.3 Command round trip

```mermaid
sequenceDiagram
  autonumber
  participant U as Operator client
  participant B as Mosquitto
  participant C as CommTask
  participant K as ControlTask
  participant H as LED / buzzer
  participant I as Ingestion
  Note over U: t0 = publish time
  U->>B: PUBLISH cmd/indicator (QoS 1)
  B->>C: deliver (via serial bridge)
  C->>K: qControlIn (topic, payload, retain flag) + task notification
  K->>K: 11 validation steps incl. priority rule
  K->>H: apply output
  K->>K: read back actual state
  K->>C: qOutbound (ack)
  C->>B: PUBLISH ack (QoS 1)
  B->>U: ack
  Note over U: t1 = ack received, RTT = t1 - t0
  B->>I: ack stored in InfluxDB (command)
```

---

## 9. Verification results

Full matrix with every condition, expected and observed result, and evidence file: `tests/test_matrix.md`.
All tests ran on the real board on 2026-12-14; P-03 and P-05 were re-tested on the morning of 2026-12-15 (`retest_p03_p05_20261215.md`). Evidence is in `tests/results/`.

### 9.1 Summary

| Category (handout) | Tests | Pass | Notes |
|---|---|---|---|
| Build and platform | 3 | 3 | — |
| Onboard peripherals | 13 | 13 | P-03 and P-05 passed on the 2026-12-15 re-test |
| FreeRTOS task behaviour | 4 | 4 | — |
| Telemetry and persistence (incl. alerts) | 5 | 5 | — |
| Remote command | 7 | 7 | — |
| Failure and recovery | 5 | 5 | — |
| Sustained run | 2 | 2 | — |
| **Total** | **39** | **39** | |

### 9.2 Onboard peripherals (controlled changes)

| Sensor / module | Controlled input | Observed |
|---|---|---|
| AHT21 humidity | Breath on the sensor | 79 → 100 %RH, `RH_HIGH` 90.37 % at 21:01:13, `RH_OK` 87.98 % at 21:02:49. Re-test: `RH_HIGH` 90.12 % at 09:10:06, `RH_OK` 87.80 % at 09:13:32 |
| AHT21 temperature | Fingertip held on the sensor | First try (room 30.5 °C): peak 31.83 °C, alarm not reached. Re-test with the finger exactly on the sensor: `TEMP_HIGH` 32.05 °C at 09:11:00 (peak 33.07 °C), `TEMP_OK` 31.30 °C at 09:11:16, below the 31.5 °C hysteresis point |
| AP3216C light | Phone torch on/off, 4× | `DOOR_OPEN` 87.48 lux, `DOOR_CLOSED` 0.36 lux |
| AP3216C proximity | Fingertip over the sensor ≥ 2 s, 3× | First try: palm too high (peaks 46–119), then 2 of 3. Re-test: `ACCESS` 1023 at 09:16:14, 09:16:32 and 09:18:01, **3 of 3**. A tap shorter than 2 s is ignored by design (2 consecutive 1 s samples) |
| ICM-20608 | Flat, tap, tilt > 15° | Rest (−0.043, 0.054, 1.037) g. `SHOCK` 0.545 g. `TILT` 41.4° → `TILT_CLEAR` 11.98° |
| Buttons, LED, buzzer | Every button; remote commands | All four actions logged. LED modes seen by eye. Buzzer heard (alarm repeat + RIGHT silence verified at 21:45 and 21:47) |

![Board in action](../../img/board_in_action.jpg)

*Figure 12. The board in action on 2026-12-15, with the matching log entries. (f) The remote `indicator ON` was acknowledged with `led_blue=true`; the PF11 "blue" channel of D4 glows yellow-green on this board. Single photos: `img/photo_02`–`photo_08`.*

### 9.3 Command latency (10 trials, `tools/cmd_client.py trials -n 10`)

| Trial | Command | RTT (ms) | `apply_ms` | Actual after |
|---|---|---|---|---|
| 1 | indicator ON | 78.4 | 0 | ON |
| 2 | indicator OFF | 73.9 | 0 | OFF |
| 3 | indicator BLINK 250 ms | 81.0 | 0 | BLINK |
| 4 | buzzer BEEP 100 ms | 80.9 | 0 | BEEP |
| 5 | indicator ON | 73.3 | 0 | ON |
| 6 | indicator OFF | 73.8 | 0 | OFF |
| 7 | indicator BLINK 250 ms | 81.0 | 1 | BLINK |
| 8 | buzzer BEEP 100 ms | 81.0 | 1 | BEEP |
| 9 | indicator ON | 73.4 | 0 | ON |
| 10 | indicator OFF | 74.8 | 0 | OFF |

| Statistic | RTT |
|---|---|
| Minimum | **73.3 ms** |
| Median | **76.6 ms** |
| Maximum | **81.0 ms** |
| Accepted | 10 / 10 |

RTT is measured on the PC from publish to ack, so both timestamps use the same clock. The board itself takes 0–1 ms (`apply_ms`). The rest is the broker, the serial bridge, and the 115200-baud link.

### 9.4 Invalid commands (`tools/cmd_client.py negative`)

All 10 cases were rejected with the expected reason, and the outputs did not change: `MALFORMED_JSON`, `UNKNOWN_VALUE`, `OUT_OF_RANGE`, `WRONG_DEVICE`, `UNKNOWN_FIELD`, `MISSING_FIELD`, `BAD_TYPE`, `BAD_VERSION`, `UNKNOWN_COMMAND`, `DUPLICATE_ID`.

Two more rejections were tested separately:
- `LOCAL_OVERRIDE` (C-05)
- `RETAINED`: a retained command replayed by the broker after reconnect was rejected 0.15 s after connecting (C-06)

### 9.5 Failure and recovery

| Test | What we did | What happened | Telemetry |
|---|---|---|---|
| F-01 Broker down | `docker compose stop mosquitto`, 60 s | Board saw the link drop at once. Backoff 1-2-4-8-16-30 s. Sensing and buttons continued, 13 records queued. LWT → OFFLINE in Grafana | — |
| F-02 Broker back | `docker compose start mosquitto` | Reconnected 16 s later **without reflashing**, backlog flushed | 54 / 54 (re-run 36 / 36) |
| F-03 Serial bridge killed | Stop the bridge 60 s, restart | Board noticed after the keep-alive timeout (33 s). It then reconnected and resent the 7 unacknowledged messages | 24 / 24 (after fix; 20 / 27 before) |
| F-04 Ingestion down | `docker compose stop ingest`, 60 s | Broker queued messages for the persistent session, written after restart | 54 / 54 |
| F-05 Buttons while offline | LEFT ×4 with the bridge down | Indicator OFF → ON → BLINK → AUTO immediately | — |

### 9.6 Sustained run (30 minutes)

| Metric | Run 1 (20:55–21:25) | Run 2 (22:06–22:36, final firmware) |
|---|---|---|
| Activity during the run | Hands-on sensor and command tests | Untouched |
| Expected / received telemetry | 360 / 360 | 360 / 360 |
| Missing (seq gaps), duplicates | 0, 0 | 0, 0 |
| Device resets (boot_id changes) | 0 | 0 |
| Timestamp source | 360 device | 360 device |
| Timestamp skew min / mean / max | 79 / 123 / 234 ms | 76 / 120 / 163 ms |
| Free heap (min ever) | 33,232 B, constant | 33,232 B, constant |
| Least free stack | ControlTask 258 / 512 words | ControlTask 268 / 512 words |
| Fault bits | 0x00 | 0x00 |

Reports: `tests/results/continuity_20261214_212529.md`, `continuity_20261214_223625.md`, `health_and_skew_20261214_*.md`.

### 9.7 Defects found by testing, and fixed

| # | Found in | Symptom | Cause | Fix | Verified by |
|---|---|---|---|---|---|
| 1 | First boot | Reset loop, `configASSERT` in `queue.c` | The I2C2 mutex was used before `i2c2_init()` had created it | Call `i2c2_init()` in `main()` before the scheduler starts | Clean boot (B-03) |
| 2 | P-12 | A DOWN long-press also re-captured the tilt reference on release, so the board alarmed while lying flat | Contact bounce on release produced a new falling edge | A new press requires the button to be up for 50 ms first | P-12 re-test |
| 3 | P-10 | The tilt alarm was one 0.8 s burst, over before anyone could press RIGHT | No repeat while the condition lasted | Tilt repeats every 2 s, temperature/RH every 10 s, until silenced or cleared | P-10 re-test |
| 4 | F-02 | Grafana showed a false OFFLINE for 24 s after the broker restart | The broker redelivered an old Last Will (QoS 1). It has no device time, so it was stamped after the newer online status | Ingestion drops repeated offline notices and keeps connectivity points in order | F-02 re-run |
| 5 | F-03 | 7 telemetry records lost when the bridge was killed | Records were removed from the queue when sent. The board uses a clean session, so nothing was resent | CommTask keeps up to 8 messages until their PUBACK and requeues them when the link drops | F-03 re-run, run 2 |

---

## 10. Limitations, justified exclusions, and acknowledgements

### 10.1 Limitations

| Limitation | Reason | Impact / mitigation |
|---|---|---|
| **Onboard RW007 Wi-Fi not used** | On this board the RW007 is reachable only in SPI raw-frame mode. That needs lwIP plus a port of the RT-Thread RW007 driver (estimated 2–3 weeks). AT mode is not wired to any USART (§2.3) | MQTT still runs on the board; only the physical link is a USB serial bridge. The transport is isolated in `link.c`, so Wi-Fi can replace it without other changes. The system is not wireless |
| RTC not used for timestamps | No CR1220 coin cell is fitted, so the RTC loses time at power-off | Time is synced from the `time` topic every 30 s (§6.3). Measured skew < 250 ms |
| LCD, LED matrix, IR receiver, SPI flash, microSD not integrated | Not required by the scenario's core functions. Time went to the required sensor, MQTT, database and recovery work. No IR remote was available | Inventoried with pins and interfaces (§3.1, PRD §3). No on-board test was run for these modules |
| No TLS | Plain MQTT on a private network | Per-account passwords and a topic ACL. Broker not exposed publicly |
| Half-open link detection takes ~30 s | If the bridge dies silently, the board only notices at the MQTT keep-alive timeout | No data is lost (unacknowledged messages are resent, F-03), but the LED shows "online" for up to ~35 s |
| Grafana temperature alert not seen Firing | The board's `TEMP_HIGH` alarm fired, but a fingertip kept the sensor above 32 °C for only ~16 s, so the Grafana rule reached Pending only | Same rule type as "humidity high", which fired. The room (28–30.5 °C) is close to the 32 °C limit; a real cabinet limit would be set from the reagent specification |
| Proximity range | The AP3216C reports > 150 counts only with a fingertip within ~1 cm (3 of 3 when held ≥ 2 s; a palm higher up peaked at 119) | The threshold could be lowered for a real cabinet entrance, at the cost of more false triggers |
| Door threshold assumes a dark cabinet | `DOOR_OPEN_LUX` = 10 lux was calibrated at night (room 0.3–0.7 lux). In daylight on an open desk the sensor reads about 9–12 lux, so the door state flaps and the 60 s reminder beeps | Inside a closed cabinet the reading is near 0 lux. For another location, re-calibrate the threshold (about 5× the closed-cabinet reading) |
| Unknown device at I2C2 address 0x10 | Probably the audio codec on the shared bus, not identified | Not used. I2C2 accesses are mutex-protected |
| Alert notifications | No SMTP or webhook in the lab | Alerts are visible in Grafana only |

### 10.2 Acknowledgements: third-party code and sources

| Component | Version | Licence | Used for |
|---|---|---|---|
| FreeRTOS Kernel | V10.3.1 (from STM32CubeF4 1.28.3) | MIT | RTOS (`firmware/lib/FreeRTOS`) |
| coreMQTT | v2.3.1 | MIT | MQTT client on the board |
| coreJSON | v3.3.0 | MIT | JSON parsing on the board |
| STM32CubeF4 HAL / CMSIS | 1.28.3 (PlatformIO package) | BSD-3-Clause / Apache-2.0 | Peripheral drivers, startup |
| RT-Thread BSP and RT-Spark schematic HW1.1 | — | Apache-2.0 | Pin assignments and register values consulted. No RT-Thread code is compiled into the firmware |
| paho-mqtt, influxdb-client, pyserial | see `requirements.txt` | EPL-2.0 / MIT / BSD | Ingestion, bridge, tools |
| Eclipse Mosquitto, InfluxDB, Grafana | Docker images | EPL-2.0 / MIT / AGPL-3.0 | Backend |

We wrote the sensor drivers (AHT21, AP3216C, ICM-20608) for STM32Cube HAL from the manufacturers' datasheets.

---

## Appendix A. Reproducing the system

The README has the full steps. Short version:

```powershell
python tools/make_secrets.py --group-id reagentguard     # creates git-ignored .env and secrets.h
cd backend; docker compose up -d --build                 # broker, InfluxDB, Grafana, ingestion
cd ../firmware; pio run -t upload                        # build and flash through the on-board ST-LINK
cd ..; python bridge/serial_link.py                      # serial link to the broker + board log
python tools/cmd_client.py indicator BLINK --blink-ms 250
python tools/cmd_client.py trials -n 10                  # latency CSV
python tools/continuity_report.py --minutes 30           # sustained-run report
```

## Appendix B. Evidence index (`tests/results/`)

| Evidence | Files |
|---|---|
| Build and upload | `build_20261214.txt` |
| Serial logs (boot, I2C scan, tasks, health) | `serial_20261214_204831.log`, `serial_20261214_220005.log`, `serial_20261214_220422.log` |
| Hands-on sensor and button demo | `demo_20261214_205726.csv` |
| Telemetry sample from the broker | `telemetry_sample_20261214.json` |
| InfluxDB records | `influx_last_points_20261214.csv` |
| Commands, latency, rejections | `commands_c01_c03_20261214.md`, `latency_20261214_205535.csv`, `negative_20261214_205547.csv` |
| Failure and recovery | `failure_tests_*.log`, `failure_f03_bridge_*.log`, `continuity_20261214_2152*.md` to `_220504.md` |
| 30-minute runs and health | `continuity_20261214_212529.md`, `continuity_20261214_223625.md`, `health_and_skew_*.md` |
| Alerts | `alerts_20261214_*.log`, `continuity_20261214_23*.md` |
| Re-test of P-03 / P-05 (2026-12-15) | `retest_p03_p05_20261215.md`, `serial_20261215_084920.log` |
| Screenshots | `screenshots/01`–`10` |
| Photos | `img/board_annotated.jpg`, `img/board_in_action.jpg`, `img/photo_01`–`photo_08` |
