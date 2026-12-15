# ReagentGuard — BCA182 Project 2

Logging, monitoring and controlling on the **RT-Spark (Spark-1) STM32F407ZGT6** board.
The board watches a reagent cabinet: temperature/humidity (storage limits), light
(door open), proximity (hand at the entrance) and motion (shock / tilt). It publishes
MQTT telemetry and events, which are stored in InfluxDB and shown in Grafana, and it
obeys validated MQTT commands for its LED, buzzer and alarm.

**Firmware stack:** STM32Cube HAL/LL + FreeRTOS 10.3.1 + PlatformIO (`framework = stm32cube`). No Arduino.

Full design: [`docs/PRD.md`](docs/PRD.md) · Board schematic: [`docs/RT-Spark_schematic_HW1.1.pdf`](docs/RT-Spark_schematic_HW1.1.pdf)

---

## 1. Architecture

```mermaid
flowchart LR
  subgraph Board["RT-Spark STM32F407 (FreeRTOS)"]
    S["SensorTask P3<br/>AHT21, AP3216C"] -->|qTelemetry| C["CommTask P2<br/>coreMQTT"]
    M["MotionTask P4<br/>ICM-20608 50 Hz"] -->|qMotionWin| S
    S & M -->|events| K["ControlTask P5<br/>LED, buzzer, buttons"]
    C -->|commands| K
    K -->|acks, events, status| C
  end
  C <-->|"MQTT bytes over USART1<br/>(ST-LINK USB VCP)"| B["bridge/serial_link.py<br/>(serial ↔ TCP pipe)"]
  B <-->|"TCP 1883"| Q["Mosquitto<br/>(auth + ACL)"]
  Q --> I["ingest service<br/>(validate, timestamp)"] --> D[("InfluxDB 2.7")] --> G["Grafana<br/>dashboard"]
  O["tools/cmd_client.py<br/>(operator)"] -->|cmd/*| Q
  Q -->|ack| O
```

| Topic (`bca182/<GROUP_ID>/…`) | Direction | QoS / retain | Content |
|---|---|---|---|
| `telemetry` | board → cloud | 1 | 5 s aggregated record (all three sensors) |
| `event` | board → cloud | 1 | `SHOCK`, `TILT`, `DOOR_OPEN`, `TEMP_HIGH`, `ACCESS`, `BUTTON`, … |
| `status` | board → cloud | 1, **retained** + LWT | online/offline, requested vs actual outputs, faults |
| `ack` | board → cloud | 1 | `cmd_id`, accepted/rejected + reason, **actual** state read back from GPIO |
| `cmd/indicator` `cmd/buzzer` `cmd/alarm` | cloud → board | 1, never retained | `{"v":1,"cmd_id":…,"device_id":…, …}` |
| `time` | ingest → board | 0 | `{"epoch_ms":…}` every 30 s (board has no RTC battery) |

Payload fields and validation rules: PRD §7. InfluxDB schema: PRD §8.2.

### Limitation: onboard Wi-Fi (RW007) is not used — documented and justified
The RT-Spark's RW007 module is wired to **SPI2** (schematic sheet 10). In SPI mode it is a
raw-frame network card, so the STM32 must run its own TCP/IP stack (lwIP) plus a port of
RT-Thread's RW007 SPI driver. The simpler AT-command mode is **not reachable**, because
the module's UART pins land on PB13/PC3, which have no USART function. That port was
estimated at 2–3 weeks (PRD §6), which did not fit the deadline. Instead:

* The **board is still the MQTT client.** coreMQTT runs on the STM32, with CONNECT and
  credentials, LWT, SUBSCRIBE, QoS 1, keep-alive and reconnect/backoff.
* Only the physical link differs. MQTT bytes travel over the ST-LINK USB virtual COM port
  (USART1) and `bridge/serial_link.py` pipes them to the broker's TCP port. It is a dumb
  byte pipe, like a modem: it does not parse or generate MQTT.
* The transport is isolated in `firmware/src/link.c` (`TransportInterface_t`). An RW007/lwIP
  socket transport can replace it without touching any task, topic or payload.

---

## 2. Hardware used (RT-Spark HW1.1)

| Function | Part | Interface | Pins | Notes |
|---|---|---|---|---|
| Temperature / RH | **AHT21** (handout: AHT10) | software I2C, addr 0x38 | SCL PE0, SDA PE1 | Same command set as AHT10; AHT2x init via status bit 3; CRC checked |
| Light / proximity | AP3216C | I2C2, addr 0x1E | SCL PF1, SDA PF0 | Lux = count × 0.36 (range 0) |
| Accel / gyro | ICM-20608-G | I2C2, addr 0x68 | SCL PF1, SDA PF0 | ±4 g, ±2000 °/s, 50 Hz, WHO_AM_I 0xAF |
| LEDs | D4 red/blue | GPIO, **active-low** | red PF12, blue PF11 | |
| Buzzer | active buzzer + SS8050 | GPIO, active-high | PB0 | |
| Buttons | LEFT/DOWN/RIGHT/UP | EXTI, active-low | PC0 / PC1 / PC4 / PC5 | |
| Debug + serial | on-board ST-LINK/V2-1 | SWD + USART1 VCP 115200 | PA13/PA14, PA9/PA10 | One USB-C cable ("USB-DBG") |
| Clock | 8 MHz HSE | PLL 168 MHz | | Falls back to HSI if HSE fails (fault bit) |

Not used (justified in the report): LCD, LED matrix, IR, RW007 Wi-Fi, SPI flash, microSD,
RTC (no CR1220 cell fitted), USB-device port, RS485, CAN, audio, PMODs. Full inventory: PRD §3.

## 3. Firmware design

| Task | Prio | Period / trigger | Stack (words) | Job |
|---|---|---|---|---|
| ControlTask | 5 | notification / queue, ≤ 10 ms | 512 | Owns all outputs, buttons, command validation (11 steps), priority rule, acks |
| MotionTask | 4 | `vTaskDelayUntil` 20 ms | 512 | ICM-20608, vibration RMS / peak, SHOCK & TILT detection |
| SensorTask | 3 | `vTaskDelayUntil` 1000 ms | 640 | AP3216C 1 s, AHT21 2 s, door/access/threshold events, 5 s telemetry record |
| CommTask | 2 | MQTT loop | 1024 | coreMQTT session, publish/subscribe, reconnect with 1–30 s backoff |
| HealthTask | 1 | 1000 ms | 512 | Watchdog feed only if every task checked in; heap/stack report every 30 s |

| RTOS object | Type | Why |
|---|---|---|
| `qTelemetry` (60) | queue | Sensor → Comm. Buffers 5 min of records while offline; drop-oldest + `dropped` counter |
| `qMotionWin` (8) | queue | Motion → Sensor, one 1 s statistics window per item |
| `qControlIn` (8) | queue | Commands + events → ControlTask (one serialized input = no races on outputs) |
| `qOutbound` (10) | queue | ControlTask → CommTask: acks, events, status changes |
| `mbOutputState` | length-1 queue (mailbox) | Latest actual/requested state for status messages |
| `mtxI2C2` | mutex (priority inheritance) | AP3216C and ICM-20608 share hardware I2C2 |
| UART TX mutex | mutex | Log lines and link frames never interleave on USART1 |
| `egNet` | event group | LINK_UP / MQTT_UP / TIME_OK for the AUTO LED pattern |
| Button bits | direct-to-task notification | EXTI ISR → ControlTask (debounce in the task) |
| Local-override timer | software timer | 60 s LOCAL hold expiry → ControlTask |

**Priority rule (PRD 7.6).** Any button press makes the owner **LOCAL** for 60 s. While
LOCAL, remote commands that raise or change an output (ON, BLINK, AUTO, BEEP, LOCATE,
armed:true) are rejected with `LOCAL_OVERRIDE`. OFF, SILENCE and disarm are always
accepted. A DOWN long-press (3 s) ends LOCAL.

| Button | Action |
|---|---|
| LEFT | Cycle indicator mode OFF → ON → BLINK → AUTO (LOCAL) |
| RIGHT | Silence buzzer / door reminder (LOCAL) |
| UP | Toggle alarm armed / disarmed (LOCAL) |
| DOWN | Short: re-capture tilt rest position. Long 3 s: end LOCAL → AUTO |

**AUTO LED pattern:** blue 100 ms flash every 2 s = online and OK · red flash every 2 s = offline ·
red solid = door open · red fast blink = alarm (temperature/RH high, tilt, recent shock).

---

## 4. Rebuild and run (Windows; macOS/Linux use the same commands with `/`)

### 4.1 Prerequisites
| Tool | Version used | Install |
|---|---|---|
| VS Code + PlatformIO IDE | PlatformIO Core 6.x, platform `ststm32@20.0.0` | VS Code extension "PlatformIO IDE" |
| ST-LINK USB driver | STSW-LINK009 | st.com (Windows often installs it automatically) |
| Python | 3.10+ | python.org |
| Docker Desktop | with WSL 2 | `wsl --install --no-distribution`, reboot, `winget install -e --id Docker.DockerDesktop` |

### 4.2 Secrets (never committed)
```powershell
python tools/make_secrets.py --group-id reagentguard   # use your assigned group ID if you get one
```
This creates `backend/.env` and `firmware/include/secrets.h` (both git-ignored) from the
committed templates `backend/.env.example` and `firmware/include/secrets.example.h`, with
random passwords. The firmware build reads `GROUP_ID` from `backend/.env`.

### 4.3 Backend (broker, database, dashboard, ingestion)
```powershell
cd backend
docker compose up -d --build
docker compose ps          # 4 services "running"
docker compose logs -f ingest
```
* Grafana: <http://localhost:3000>. Log in with `GRAFANA_ADMIN_USER` / `GRAFANA_ADMIN_PASS` from `.env`, then open dashboard **BCA182 → ReagentGuard**.
* Alerts: four Grafana-managed rules are provisioned from
  `backend/grafana/provisioning/alerting/reagentguard_alerts.yml` (device silent > 30 s, temperature > 32 °C,
  humidity > 90 %RH, shock in the last minute). They show on **Alerting → Alert rules** and in the
  dashboard's **Active alerts** panel. No contact point is configured, so nothing is emailed.
  `python tools/alert_watch.py --minutes 3` prints every state change.
* InfluxDB UI: <http://localhost:8086> (`INFLUX_ADMIN_USER` / `INFLUX_ADMIN_PASS`), bucket `bca182`.
* Ingest restarts automatically. MQTT reconnects with 1–60 s backoff. If InfluxDB is
  down, up to 10 000 points are buffered in memory and retried with 1–60 s backoff. Invalid
  messages go to `backend/ingest/data/dead_letter.jsonl`.

### 4.4 Firmware: build, upload, serial log
```powershell
cd firmware
pio run                    # build   (or PlatformIO sidebar: Build)
pio run -t upload          # flash through the on-board ST-LINK (USB-DBG port)
```
Board manifest: PlatformIO has no RT-Spark board, so `black_f407zg` is used. It has the
identical MCU (STM32F407ZGT6, 1 MB flash / 128 KB RAM, same startup and linker script).
Board-specific settings (HSE = 8 MHz in `stm32f4xx_hal_conf.h`, pin map in `board.h`) are in
this project. FreeRTOS kernel, the `ARM_CM4F` port and `heap_4` are vendored in
`firmware/lib/FreeRTOS`, configured by `firmware/include/FreeRTOSConfig.h`.

### 4.5 Connect the board to the broker
```powershell
.venv\Scripts\activate            # or: python -m venv .venv; pip install -r tools/requirements.txt
python bridge/serial_link.py      # auto-detects the ST-LINK COM port; --port COM7 to force
```
The bridge prints the board's diagnostic log and saves it to `tests/results/serial_*.log`.
Expected sequence: boot banner → sensor init OK → `I2C2 scan: 0x1E 0x68 …` →
`MQTT connected` → `time synced` → `rec #1 T=… RH=… lux=…` every 5 s.
(The bridge holds the COM port, so `pio device monitor` cannot run at the same time.)

### 4.6 Send commands (operator account)
```powershell
python tools/cmd_client.py indicator BLINK --blink-ms 250
python tools/cmd_client.py indicator ON
python tools/cmd_client.py buzzer BEEP --duration-ms 500
python tools/cmd_client.py buzzer LOCATE
python tools/cmd_client.py alarm false
python tools/cmd_client.py negative        # malformed / invalid commands -> all must be rejected
python tools/cmd_client.py trials -n 10    # latency: min / median / max RTT -> CSV
```
Any MQTT client (e.g. MQTT Explorer) also works with the `MQTT_OPERATOR_*` account.

---

## 5. Verification
Test matrix: [`tests/test_matrix.md`](tests/test_matrix.md). Evidence goes in `tests/results/`.

| Test | How |
|---|---|
| Sensor changes | Warm the AHT21 with a finger · cover/uncover the AP3216C · hand over it · tap / tilt the board |
| Command latency (≥ 10) | `python tools/cmd_client.py trials -n 10` |
| Rejections | `python tools/cmd_client.py negative` |
| Broker outage | `docker compose stop mosquitto`, wait 60 s, `docker compose start mosquitto`. Board keeps sensing, buffers ≤ 60 records, reconnects without reflashing |
| Ingest / DB outage | `docker compose stop ingest` (or `influxdb`), then start again. Persistent session and buffer mean no data loss |
| 30-min run | Leave everything running, then `python tools/continuity_report.py --minutes 30` |

---

## 6. Repository layout
```
firmware/   platformio.ini, include/ (FreeRTOSConfig.h, app_config.h, board.h, secrets.example.h),
            src/ (tasks, drivers, link), lib/ (FreeRTOS, coreMQTT, coreJSON), scripts/
backend/    docker-compose.yml, .env.example, mosquitto/, ingest/, grafana/
bridge/     serial_link.py (USART1 <-> broker TCP)
tools/      make_secrets.py, cmd_client.py, continuity_report.py, demo_watch.py, alert_watch.py, mqtt_view.py
tests/      test_matrix.md, results/
docs/       PRD.md, RT-Spark schematic
```

## 7. Third-party code and licences
| Component | Version | Licence | Where |
|---|---|---|---|
| FreeRTOS Kernel | V10.3.1 (from STM32CubeF4 1.28.3) | MIT | `firmware/lib/FreeRTOS` |
| coreMQTT | v2.3.1 | MIT | `firmware/lib/coreMQTT` |
| coreJSON | v3.3.0 | MIT | `firmware/lib/coreJSON` |
| STM32CubeF4 HAL / CMSIS | 1.28.3 (PlatformIO `framework-stm32cubef4`) | BSD-3-Clause / Apache-2.0 | PlatformIO package |
| `stm32f4xx_hal_conf.h` | from ST template (HSE changed to 8 MHz) | BSD-3-Clause | `firmware/include` |
| paho-mqtt, influxdb-client, pyserial | see `requirements.txt` | EPL-2.0 / MIT / BSD | Python tools |
| Mosquitto, InfluxDB, Grafana | Docker images in `docker-compose.yml` | EPL-2.0 / MIT / AGPL-3.0 | backend |

The sensor drivers (AHT21, AP3216C, ICM-20608) were written for STM32Cube HAL from the
manufacturers' datasheets. The RT-Thread drivers were consulted for register values only.
Pin assignments come from the RT-Spark HW1.1 schematic and the RT-Thread BSP (Apache-2.0).
