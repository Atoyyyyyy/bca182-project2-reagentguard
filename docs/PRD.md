# PRD — BCA182 Project 2: Logging, Monitoring, and Controlling on the RT-Spark STM32F407

| Item | Value |
|---|---|
| Document | Product Requirements Document (PRD) |
| Version / status | v0.3 — **Scenario A (ReagentGuard) confirmed. Implementation built** (firmware, backend, bridge, tools; see README). On-board checks still pending |
| Date | 2026-12-08 (v0.1); 2026-12-14 (v0.2: pin map, Wi-Fi interface, open questions); 2026-12-14 (v0.3: deadline 2026-12-15 → Wi-Fi Path 4, implementation) |
| Course | BCA182 Embedded Systems Programming, MSU-IIT (handout © September 2026) |
| Group ID | `[GROUP-ID]` (placeholder, to be assigned) |
| Source of truth | `BCA182 - Project 2.pdf` (the "handout") for requirements; `docs/RT-Spark_schematic_HW1.1.pdf` for hardware; board photos in `img/` |

> **Legend**
> - **TO VERIFY**: the provided sources do not show this fact (or it is unreadable). Do not code against it until it has been checked with the official schematic, a continuity meter, or an on-board test such as an I2C scan. Every TO VERIFY item is listed in §14.3.
> - **TBD-CAL**: a threshold to set by measurement during calibration. It is not a hardware fact.
> - Handout references use the codes defined in §9.1 (e.g. `H-FW p.4`).

### Source images

The `img/` folder contains **four photographs of the board, not a schematic or pin table.** They show the silkscreen, the module labels, and the component placement. They do **not** show how any onboard component is wired to the MCU.

| Code | File | What it shows |
|---|---|---|
| IMG-1 | `img/17c675f0-2d41-40b2-b5bf-725079054bf1.jpg` | Front close-up (portrait): MCU, buzzer, buttons, microSD slot, RS485/CAN terminals, USB-DEV/USB-DBG, RTC coin-cell holder |
| IMG-2 | `img/1ae3478f-381e-4cc6-b59c-0b026f839254.jpg` | **Back side.** 40-pin header labels, two 2×6 PMOD pin-label groups, "5V DAT GND" header, BOOT0 pad, J1–J4 pads, "HW: V1.1 24/23" |
| IMG-3 | `img/1c72f430-eea5-4787-afac-896695e29aa2.jpg` | Front (portrait): partly shows the LCD and the frosted square cover |
| IMG-4 | `img/de62e3b1-e0d7-4927-b497-10602edabbd5.jpg` | Front, full angled view: RW007 Wi-Fi module, LCD, PMOD1/PMOD2, IR receiver, Winbond SOIC-8 chip, candidate sensor packages |

### Board documentation (added in v0.2)

The `img/` photos could not show the wiring, so v0.2 uses the vendor's published board files. All three sources agree on every pin cross-checked below.

| Code | Source | What it gives |
|---|---|---|
| **SCH-n** | `docs/RT-Spark_schematic_HW1.1.pdf`, sheet *n* (KiCad export, title block **"Rev: HW1.1"**, 2023-06-10, www.rt-thread.org). Upstream: `RT-Thread-Studio/sdk-bsp-stm32f407-spark`, `docs/星火1号开发板原理图_V1_0.pdf` (the file name says V1_0, but every sheet's title block says HW1.1, matching IMG-2) | Authoritative net-to-pin mapping, I2C addresses printed on the sheet, part numbers |
| **BSP** | RT-Thread `bsp/stm32/stm32f407-rt-spark`: `README_EN.md`, `board/Kconfig`, `board/CubeMX_Config/CubeMX_Config.ioc`, `board/ports/*` | Pin numbers used by the vendor's own drivers, clock tree, bus assignments |
| **SDK** | `RT-Thread-Studio/sdk-bsp-stm32f407-spark/projects/*` (example `main.c` / `rtconfig.h`) | Active levels (LED, keys, buzzer), IR pin, LCD resolution |

RT-Thread pin numbers decode as `port × 16 + pin` with A = 0 (for example, `81` = 5×16+1 = **PF1**).

> **Still needs the physical board.** A schematic says how the board was designed, not that your unit matches it. M1–M4 confirm each line with a GPIO toggle, an I2C bus scan, or a continuity check, and record it in §3.5.

### Board identification (confirmed from photos)

| Item | Value read | Source |
|---|---|---|
| Board | "RT-Spark 星火①号" (Spark-1), "powered by RT-Thread" | IMG-1, IMG-3, IMG-4 |
| MCU marking | **STM32F407ZGT6** | IMG-1, IMG-3, IMG-4 |
| Hardware revision | **HW: V1.1**; silkscreen date "24/23" (meaning TO VERIFY) | IMG-2 |
| Vendor URL | www.rt-thread.org | IMG-2 |

---

## 1. Overview

### 1.1 Project goal
Build an end-to-end IoT system on the **actual RT-Spark (STM32F407ZGT6) board**. The board senses its environment with its onboard sensors, sends timestamped telemetry over MQTT, stores it in InfluxDB, shows it in Grafana, and accepts validated remote commands that change a physical onboard output. A local button can also change that output, following a documented priority rule (`H-OV p.1`, `H-RC p.5`).

### 1.2 The three required capabilities

| Capability | What "done" means | Handout |
|---|---|---|
| **Logging** | Real, device-originated, timestamped measurements are stored in InfluxDB with consistent measurements, fields, units, and tags | `H-TS p.4–5` |
| **Monitoring** | A Grafana dashboard shows current and historical conditions, connectivity, last-data time, commanded vs actual state, and at least one threshold alert | `H-TS p.5` |
| **Controlling** | At least two distinct MQTT commands change a fitted onboard output. Each gets an acknowledgment that reports the *actual* result. A local button follows documented priority rules | `H-RC p.5` |

> **Completeness gate (`H-AC p.7`).** A dashboard without sensor-originated data, a command widget without working onboard actuation, or firmware not built with STM32Cube + PlatformIO + FreeRTOS is **not a complete submission**.

### 1.3 Required stack (non-negotiable)

| Layer | Required | Forbidden |
|---|---|---|
| Firmware framework | STM32Cube HAL/LL (`framework = stm32cube`) | **Arduino** (`H-RQ p.2`, `H-IR p.8`) |
| RTOS | FreeRTOS kernel, portable layer, `FreeRTOSConfig.h` | Any other RTOS (`H-FW p.4`) |
| Build/upload | PlatformIO in VS Code (STM32CubeMX may *assist* with configuration only) | Building or flashing outside PlatformIO for the final deliverable |
| Transport | MQTT (broker ≠ database, Grafana ≠ actuator transport) | Grafana as the command path (`H-F1 p.2`) |
| Storage/visualization | InfluxDB + Grafana via an ingestion service | — |
| Version control | GitHub with meaningful commits, no secrets | Committing credentials (`H-IR p.8`) |

### 1.4 Scope and non-goals
- **In scope:** all three onboard sensors; buttons; LED(s); buzzer; LCD; Wi-Fi; RTC; SPI Flash and microSD where usable; IR receiver and LED matrix, either integrated or documented as limitations.
- **Non-goals:** servo control (`H-RC p.5`), running an InfluxDB client on the MCU (`H-TS p.5`), OTA updates, and TLS on the device unless the Wi-Fi path makes it cheap (see §7.7).

---

## 2. Application scenario

The handout requires an original, justified scenario that uses **environmental, light/proximity, and motion** measurements (`H-HW p.3`).

### 2.1 Scenario A — "ReagentGuard": lab reagent cabinet condition and access monitor
The board sits on a shelf inside a reagent, specimen, or electronics-component cabinet. Any cabinet, drawer, or closable box works for the demo.

| Sensor | What it measures | Why it matters here | Event, local feedback, remote action |
|---|---|---|---|
| AHT10 (environmental) | Temperature (°C), relative humidity (%RH) | Reagents and components degrade outside storage limits. In a humid tropical climate, RH is often the limiting factor | `TEMP_HIGH` / `RH_HIGH` → LED warning pattern + short beeps → Grafana alert |
| AP3216C (light) | Ambient light (lux) | A closed cabinet is dark, so a rise in light means **the door is open** (access event and light exposure for light-sensitive reagents) | `DOOR_OPEN` → LED pattern. Door open > 60 s → reminder beep. Remote: silence |
| AP3216C (proximity) | Proximity counts | Detects a hand or object at the cabinet entrance (who is reaching in), or whether a monitored item is present | `ACCESS` event logged. Shown on LCD |
| ICM20608 (motion) | 3-axis accel (g), 3-axis gyro (°/s) | Detects **shock** (cabinet bumped, items knocked over, earth tremor in a seismically active region), **tilt** (cabinet or board displaced), and **rotation** (cabinet being moved) | `SHOCK` / `TILT` → alarm beep if armed. Remote: arm/disarm alarm |

**Remote control:** indicator mode (OFF / ON / BLINK / AUTO), buzzer (BEEP / SILENCE / LOCATE pattern), and alarm arm/disarm.
**Local input:** a button silences the alarm and cycles the indicator mode, which starts a local override (§7.6).

### 2.2 Scenario B — "DeskSense": study-desk comfort and presence coach
The board sits on a student's desk.

| Sensor | Use | Strength |
|---|---|---|
| AHT10 | Comfort and heat-index estimate | Good |
| AP3216C light | Is reading light adequate? | Good |
| AP3216C proximity | Is the user present? Tracks sitting time and triggers break reminders | Good |
| ICM20608 | Desk-bump or activity index; detects the board/laptop lid being moved | **Weak.** The motion signal is not central to the problem and is hard to justify |

Remote control: "focus mode" indicator, break-reminder buzzer, display page.

### 2.3 Comparison and recommendation

| Criterion | A: ReagentGuard | B: DeskSense |
|---|---|---|
| All three sensor classes meaningful, none redundant | ✅ Strong: each sensor answers a different question (condition / access / physical disturbance) | ⚠️ Motion is contrived |
| Demonstrable in a classroom | ✅ Any box or drawer. Controlled changes are easy (cover/uncover, hand, tap, tilt, warm finger) | ✅ Desk |
| Rich local-feedback events | ✅ Door-open-too-long, shock, out-of-range | ⚠️ Mostly reminders |
| Meaningful remote control | ✅ Silence/arm an alarm, locate beep, status indicator | ⚠️ Mostly cosmetic |
| Threshold alert in Grafana | ✅ Temperature/RH limits, shock events | ✅ Comfort limits |
| Originality | ✅ Suggested domain ("laboratory environmental monitoring", `H-HW p.2`), with original access and shock-detection angles | ✅ "Workspace-condition" domain |

**Recommendation: Scenario A (ReagentGuard).** It is the only option where the motion sensor has a clearly justified safety role, and every event leads to a concrete local or remote action. That directly serves the "original, coherent application" rubric line (`H-AC p.7`). It is also easy to demonstrate repeatably, which the verification plan needs (`H-VE p.5–6`).

> **CHOSEN SCENARIO: A — ReagentGuard** (confirmed 2026-12-14).

### 2.4 Operating conditions (Scenario A — initial values, all configurable in `app_config.h`)

| Parameter | Default | Hysteresis / timing | Notes |
|---|---|---|---|
| `TEMP_HIGH_C` | **32.0 °C** (v0.3; was 30.0) | 0.5 °C | Measured room baseline on 2026-12-14 was 29.4 °C, so 30 °C would false-alarm. Demo: warm finger. Production value depends on the reagent spec |
| `RH_HIGH_PCT` | **90 %RH** (v0.3; was 70) | 2 %RH | Measured room baseline was 83.6 %RH (tropical climate), so 70 %RH would alarm constantly. Demo: breathe on the sensor |
| `DOOR_OPEN_LUX` | **10 lux** (calibrated 2026-12-14) | 2 consecutive samples | Measured: room light 0.3–0.7 lux at the sensor, phone torch 19.7–27.3 lux. The demo simulates "door opened" with the torch. Re-calibrate inside a real cabinet |
| `DOOR_OPEN_TOO_LONG_S` | 60 s | — | Starts a reminder beep every 10 s |
| `ALARM_REPEAT_MS` | 2 s (v0.3) | — | `TILT` alarm burst repeats while tilted, until RIGHT or remote `SILENCE`. Added after the hardware demo: a single 0.8 s burst ended before anyone could press RIGHT |
| `WARN_REPEAT_MS` | 10 s (v0.3) | — | `TEMP_HIGH` / `RH_HIGH` warning chirp repeats until silenced or the value returns below the hysteresis band |
| `PROX_NEAR` | **150 counts** (calibrated 2026-12-14) | 2 consecutive samples | Measured: idle 0–10, hand hovering 2–3 cm ≈ 20, palm over the sensor 298–343. So "near" means a hand within about 1 cm |
| `SHOCK_G` | 0.5 g deviation from 1 g | 2 s lockout | Evaluated on each 20 ms motion sample |
| `TILT_DEG` | 15° from the calibrated rest vector | Sustained 2 s | Rest vector is captured at boot or with a long press |

---

## 3. Hardware inventory

> **Evidence rule.** The "Pins", "Interface/bus", and "I2C address" columns may only contain facts read from the handout, the photos, or the board documentation listed at the top (SCH / BSP / SDK). The handout lists the components (`H-HW p.3`) but does not map them. In v0.1 almost everything here was TO VERIFY. **v0.2 fills it from the HW1.1 schematic.** An item stays "TO VERIFY" only where no source shows it, and every row still needs its on-board check in §3.5.

### 3.1 Required sensors

| Component | Interface/bus | Pins | I2C addr | Proposed use | Evidence to capture | Status / limitations | Source |
|---|---|---|---|---|---|---|---|
| **AHT10** temp/RH (fitted part: **AHT21**, see note) | **Bit-banged (software) I2C**. PE0/PE1 have no hardware-I2C function, and the schematic labels this bus "SOFT-I2C" | SCL **PE0**, SDA **PE1**. No INT line | **0x38** (printed on SCH-6) | Cabinet temperature and RH, sampled every 2 s | Serial log and Grafana trace of a warm-finger test with units and timestamps | Has its own bus, so it needs no mutex if SensorTask is its only user. Driver written against the datasheet (vendor driver targets RT-Thread, `H-HW p.3`) | SCH-5, SCH-6; BSP `Kconfig` (`swi2c3`: 64/65) |
| **AP3216C** light/proximity | **Hardware I2C2** (shared bus) | SCL **PF1**, SDA **PF0**, INT **PG13** (`APS_INT`) | **0x1E** (printed on SCH-6) | Ambient light (door open) and proximity (access), sampled every 1 s | Cover/flashlight and hand tests, repeated ≥ 3× | Shares I2C2 with the ICM-20608 and the audio codec → `mtxI2C2`. Lux conversion depends on the configured range (datasheet) | SCH-5, SCH-6; BSP `Kconfig` (i2c2: 81/80) |
| **ICM20608** accel/gyro (fitted part: **ICM-20608-G**) | **Hardware I2C2** (CS tied to 3V3, which selects I2C mode) | SCL **PF1**, SDA **PF0**, INT **PG12** (`ICM_INT`) | **0x68** (AD0 tied to GND; printed on SCH-6) | Shock, tilt, and rotation at 50 Hz | Raw axes at rest (z ≈ 1 g), 90° tilt axis swap, tap → `SHOCK` event | INT is wired, so MotionTask can wake on data-ready instead of polling. Board-frame axes from the "Y↑ X→" silkscreen (IMG-4) | SCH-5, SCH-6; SDK `03_driver_axis/rtconfig.h` |

> **AHT10 vs AHT21.** The handout says AHT10. SCH-6 shows an **AHT21** at the same address (0x38). Both start a measurement with `0xAC 0x33 0x00` and return the same 20-bit humidity / 20-bit temperature format. The difference is start-up: the AHT2x checks status bit 3 (calibrated) and, if it is clear, runs its own init sequence instead of the AHT10's `0xE1`. Write the driver for the AHT21, keep the handout's name in requirements, and state the real part in the report.

### 3.2 User inputs, indicators, and display

| Component | Interface/bus | Pins | I2C addr | Proposed use | Evidence to capture | Status / limitations | Source |
|---|---|---|---|---|---|---|---|
| Buttons **UP, DOWN, LEFT, RIGHT** | GPIO input, **active-low**, internal pull-up, EXTI on the falling edge | UP **PC5**, DOWN **PC1**, LEFT **PC0**, RIGHT **PC4** (EXTI lines 5, 1, 0, 4, so no two buttons share a line) | — | LEFT: cycle indicator mode (starts local override). RIGHT: silence/acknowledge. UP: next LCD page. DOWN long-press: end override / re-capture rest vector | Serial log showing 10 presses → 10 debounced events, plus visible effect | IRQ handlers: `EXTI0`, `EXTI1`, `EXTI4`, `EXTI9_5` | SCH-5; BSP README; SDK `02_basic_irq_beep` |
| **RESET** button (red) | Hardware reset: `BTN_RESET` → NRST (shared with the ST-LINK's `T_RESET`) | NRST | — | Used in the power-cycle/reset test | Boot log with reset cause (`PINRSTF`) | Not application-controlled | SCH-1, SCH-6 |
| **User LEDs** (D4, one red/blue two-colour package) | GPIO output, **active-low**: common anode to 3V3 through 2 kΩ, so writing 0 turns it on | Red **PF12**, Blue **PF11** | — | Main status/command indicator (OFF / ON / BLINK / AUTO patterns) | Photo or video of each mode before/after a command | **Two** controllable LEDs. SCH-1/SCH-6 declare a `LED_GREEN` port, but no MCU pin drives it on SCH-5. Other lit LEDs in the photos are power/debug indicators | SCH-5, SCH-6; BSP README; SDK `02_basic_rgb_led` |
| **RGB LED** | **No discrete RGB LED.** Colour output comes from the LED matrix below | — | — | Colour-coded AUTO status (green/amber/red) on the matrix | Photo of each colour | v0.1's "not identifiable" is resolved: the matrix is the RGB device | SCH-6 |
| **Buzzer** (BUZ1) | GPIO on/off. **Active buzzer** (SCH-6 label 有源蜂鸣器 = "active buzzer"), low-side SS8050 NPN (Q1) | **PB0**, **active-high** | — | Alarm, reminder, and locate beeps. Remote BEEP/SILENCE | Video with audio of the BEEP command + ack | Fixed tone, so no PWM needed. Patterns come from on/off timing | SCH-5, SCH-6; SDK `02_basic_irq_beep` |
| **LCD** (CN2, 24-pin FPC) | **8-bit 8080 parallel over FSMC**, Bank 1 NE3. Controller: ST7787 per BSP (driver also probes ST7789V3 ID) | CS **PG10** (NE3), DC/RS **PD13** (A18), RD **PD4** (NOE), WR **PD5** (NWE), D0–D7 **PD14, PD15, PD0, PD1, PE7, PE8, PE9, PE10**, RST **PD3**, TE **PD6**, backlight **PF9** (TIM14_CH1 PWM via Q3) | — | Local status pages: readings, alarm, network state | Photo of live readings updating | **240 × 240**. Effort is now bounded: FSMC init + a small command set. Time-box still applies (R-4) | SCH-5, SCH-8; BSP `drv_lcd.c`; SDK `drv_lcd.h` |
| **LED matrix** (under the frosted cover) | **19 × SK6805** (WS2812-compatible serial RGB) | DATA **PA7** (TIM3_CH2 PWM + DMA1 Stream 5, ch 5), enable **PF2** | — | Colour status / alarm indicator | Photo of each colour state | 800 kHz WS2812 timing is generated by timer PWM + DMA. The DMA buffer must stay out of CCM | SCH-5, SCH-6; BSP `drv_matrix_led.c` |
| **IR receiver** (U9, IRM-H638T) | Digital input; timer input capture for NEC decoding | OUT **PF8**. IR LED transmitter on **PB1** (TIM3_CH4) via Q2 | — | Optional: local IR remote as a second local input (same priority as buttons) | Decoded key codes in the serial log, or a limitation note if no remote is available | Needs an IR remote to demonstrate (OQ-14) | SCH-5, SCH-6; SDK `02_basic_ir/rtconfig.h` (pin 88) |

### 3.3 Communication, time, and storage

| Component | Interface/bus | Pins | I2C addr | Proposed use | Evidence to capture | Status / limitations | Source |
|---|---|---|---|---|---|---|---|
| **Wi-Fi: RW007 module** (U12; label "RT-Thread RW007 FC584A A6E44A C745BB22", made by 上海睿赛德电子科技有限公司, on-board PCB antenna) | **SPI2, master mode** (the module's native high-speed SPI mode). **Shared bus** with the SPI Flash | SCK **PB13** (also the module's BOOT0 strap), MISO **PC2**, MOSI **PC3**, CS **PF10** (also BOOT1 strap), INT/BUSY **PG11**, RST **PG15** | — | MQTT transport | Serial log of join + broker connect, broker log, and telemetry arriving | **Highest-risk item.** The interface is now known: it is Path 1 in §6, so the host must run lwIP. Vendor max SPI clock 30 MHz | SCH-1, SCH-5, SCH-10; BSP `Kconfig` (90/29/107/111) |
| **RTC** | STM32F407 internal RTC, clocked from the **32.768 kHz LSE crystal** (fitted). VBAT from a **CR1220** holder (BAT1) | LSE on PC14/PC15 | — | Wall-clock timestamps after time sync (§8.3) | Serial: time set from `/time`, persists across reset | **The holder is empty** (IMG-1). Without a CR1220 the RTC loses time at power-off, so time must be re-synced from `/time` after every power-up | SCH-2, SCH-5; BSP `.ioc`; IMG-1 |
| **SPI Flash** (U10, **W25Q128**, 16 MB) | **SPI2** (shared with the RW007) | SCK **PB13**, MISO **PC2**, MOSI **PC3**, CS **PB12** | — | Store thresholds/settings, boot counter, last reset cause | JEDEC-ID read printed on serial (expect manufacturer 0xEF). Settings survive power cycle | Shared SPI2 → `mtxSPI2`. (The BSP's Kconfig text still says "W25Q64"; the schematic and README say W25Q128. Read the JEDEC ID to settle it) | SCH-5, SCH-7; BSP `spi_flash_init.c`, README |
| **microSD slot** (CN1) | **SDIO, 4-bit** | D0 **PC8**, D1 **PC9**, D2 **PC10**, D3 **PC11**, CK **PC12**, CMD **PD2**, card-detect **PF3** | — | Optional: offline CSV log/buffer (FatFs) | Mounted card + written file, or a limitation note | Card availability: OQ-13 | SCH-5, SCH-7; BSP `.ioc` |
| **Debug probe + UART** (Type-C "USB-DBG", U17) | Onboard **ST-LINK/V2-1** (STM32F103CBT6), SWD to the target. Its virtual COM port is wired to **USART1** | SWDIO **PA13**, SWCLK **PA14**, SWO **PB3**. VCP: USART1 TX **PA9**, RX **PA10** | — | Upload/debug via PlatformIO (`upload_protocol = stlink`). Serial diagnostics at 115200 baud over the same USB cable | PlatformIO upload output and serial monitor screenshots | One cable gives flash, debug, and serial. Windows needs the ST-LINK driver | SCH-1, SCH-12; BSP README |
| **Clocks** | HSE **8 MHz** crystal (PH0/PH1), LSE **32.768 kHz** (PC14/PC15) | — | — | SYSCLK 168 MHz: HSE 8 MHz ÷ M 4 × N 168 ÷ P 2. Q = 7 gives 48 MHz for USB/SDIO | `SystemCoreClock` printed at boot | M1 may still start on HSI, but HSE is now known to be fitted | SCH-5; BSP `.ioc` |

### 3.4 Other fitted interfaces (inventoried, not used by the application)

| Component | What is visible | Interface/pins | Project use | Source |
|---|---|---|---|---|
| USB-DEV Type-C | Labelled connector | USB OTG FS: PA11 (DM), PA12 (DP) | None (justified exclusion: not needed) | IMG-1; SCH-5 |
| RS485 terminal (A/B) + SOIC-8 transceiver | Green 2-pole terminal | USART6 (TX PG14), driver-enable `RS485_RE` PG8 | None (exclusion) | IMG-1, IMG-4; SCH-5 |
| CAN terminal (H/L) + TJA1042T/3 transceiver | Green 2-pole terminal | CAN1: RX PB8, TX PB9 | None (exclusion) | IMG-1; SCH-5, SCH-11 |
| Audio: 3.5 mm jack, codec, electret microphone capsule | Physical parts | I2S3 for audio data. Codec control on **I2C2**, the same bus as the AP3216C and ICM-20608, so expect a third address in the M4 bus scan | None (exclusion), but its presence on I2C2 matters for bus sharing | IMG-1; SCH-1, SCH-9 |
| **PMOD1** (SCH: "Type 1A/2A/6") | 2×6 header. Back-side pin labels read (Appendix A) | **SPI-type**: CS PA4, MOSI PA7, MISO PA6, SCK PA5 (SPI1), INT PE2, CS2 PE3, CS3 PE4, PE5. **PA7 is also the LED-matrix data line**, so do not use both at once | Reserved | IMG-2, IMG-4; SCH-5 |
| **PMOD2** ("Type 1A/3A" silkscreen) | 2×6 header | **UART-type (USART3)**: CTS PD11, TXD PB10, RXD PB11, RTS PD12, INT PF7, plus PF6, PF5, PF4 | Reserved: Wi-Fi fallback Path 3 (§6.3) | IMG-2, IMG-4; SCH-5 |
| 40-pin expansion header | Back-side labels fully readable (Appendix A) | See Appendix A | Spare/debug probe points | IMG-2 |
| 3-pin header "5V DAT GND" (between the PMODs) | Back-side label | Probably `LED_EXT_IO` = **PC6**, an external WS2812-strip data line (SCH-1 routes `LED_EXT_IO` to the expansion sheet). Confirm by continuity (TO VERIFY) | None | IMG-2; SCH-1, SCH-5 |
| Power: PWR-ON switch, 5V/GND and 3.3V/GND headers, power LED | Front | — | Power only | IMG-1 |
| BOOT0 pad, J1–J4 solder pads, unpopulated 2×5 pad footprint (marked "1") near microSD | Back/front | TO VERIFY | None | IMG-2, IMG-1 |

> **PMOD label assignment note.** IMG-2 is the back of the board flipped left-to-right. The upper label group (PD12/PB11/PB10/PD11 …) sits behind the front's upper connector (**PMOD2**), and the lower group (PA5/PA6/PA7/PA4 …) sits behind **PMOD1**. This positional inference matches the pin groups on SCH-5 (v0.2).

### 3.5 Pin-map verification worksheet (fill in during M0/M4–M8)

The "Documented" column is filled from SCH/BSP/SDK (2026-12-14). The last two columns are for the **on-board** check: write what you saw and the date. Do not mark a row verified from the documents alone.

| Component | Signal | MCU pin (documented) | Peripheral | I2C address | On-board check to run | Verified (result + date) |
|---|---|---|---|---|---|---|
| AHT21 ("AHT10") | SCL / SDA | PE0 / PE1 | Software I2C (GPIO open-drain) | 0x38 | Soft-I2C scan finds 0x38. Status byte has bit 3 set | |
| AP3216C | SCL / SDA / INT | PF1 / PF0 / PG13 | I2C2 (AF4) + EXTI13 | 0x1E | I2C2 scan finds 0x1E. INT toggles on a hand wave | |
| ICM-20608-G | SCL / SDA / INT | PF1 / PF0 / PG12 | I2C2 (AF4) + EXTI12 | 0x68 | `WHO_AM_I` (0x75) reads 0xAF | |
| (Audio codec) | I2C control | PF1 / PF0 | I2C2 | (record from scan) | Third address on the I2C2 scan, recorded only | |
| Buttons | UP / DOWN / LEFT / RIGHT | PC5 / PC1 / PC0 / PC4 | EXTI 5 / 1 / 0 / 4, falling edge, pull-up | — | Each press logs once | |
| User LEDs | Red / Blue | PF12 / PF11 (active-low) | GPIO push-pull | — | Write 0 → LED on | |
| LED matrix | DATA / EN | PA7 / PF2 | TIM3_CH2 + DMA1 Stream 5 | — | All 19 LEDs show one colour | |
| Buzzer | BEEP | PB0 (active-high) | GPIO | — | Write 1 → tone | |
| LCD | 8080 bus, CS, DC, RD, WR, RST, TE, BL | D0–D7 = PD14, PD15, PD0, PD1, PE7–PE10. CS PG10, DC PD13 (A18), RD PD4, WR PD5, RST PD3, TE PD6, BL PF9 | FSMC Bank 1 NE3 (8-bit), TIM14_CH1 | — | Read the controller ID. Fill the screen with a colour | |
| RW007 | SCK / MISO / MOSI / CS / INT / RST | PB13 / PC2 / PC3 / PF10 / PG11 / PG15 | SPI2 + EXTI11 | — | After reset, INT/BUSY toggles and the module answers the first SPI frame | |
| SPI Flash (W25Q128) | SCK / MISO / MOSI / CS | PB13 / PC2 / PC3 / PB12 | SPI2 (shared) | — | JEDEC ID `0xEF 0x40 0x18` | |
| microSD | CMD / CK / D0–D3 / CD | PD2 / PC12 / PC8–PC11 / PF3 | SDIO 4-bit | — | Card-detect level changes when a card is inserted | |
| IR receiver | OUT | PF8 | EXTI8 or timer capture | — | Edges logged when a remote is pressed | |
| Debug UART | TX / RX | PA9 / PA10 | USART1 → ST-LINK VCP | — | Boot banner visible in the PlatformIO monitor | |
| HSE / LSE crystals | — | PH0/PH1, PC14/PC15 | 8 MHz / 32.768 kHz | — | HSE ready flag. LSE ready flag. `SystemCoreClock` = 168000000 | |

---

## 4. System architecture

```mermaid
flowchart LR
  subgraph BOARD["RT-Spark STM32F407ZGT6 + FreeRTOS"]
    direction TB
    S1["AHT10<br/>temp, RH"]
    S2["AP3216C<br/>light, proximity"]
    S3["ICM20608<br/>accel, gyro"]
    BTN["Buttons UP/DOWN/LEFT/RIGHT"]
    OUT["LED, buzzer, LCD"]
    FW["FreeRTOS tasks<br/>Sensor, Motion, Control,<br/>Comm, Display, Health"]
    WIFI["RW007 Wi-Fi<br/>SPI2 + host lwIP"]
    S1 --> FW
    S2 --> FW
    S3 --> FW
    BTN --> FW
    FW --> OUT
    FW <--> WIFI
  end

  BROKER["MQTT broker<br/>Mosquitto 2.x<br/>auth + ACL"]
  ING["Ingestion service<br/>Python: validate,<br/>timestamp, write"]
  DB[("InfluxDB<br/>bucket bca182")]
  GRAF["Grafana<br/>dashboard + alerts"]
  CLI["Command client<br/>MQTTX or tools/cmd_client.py"]

  WIFI -- "telemetry, event, status, ack" --> BROKER
  BROKER -- "subscribe bca182/GROUP-ID/#" --> ING
  ING -- "line protocol" --> DB
  DB -- "queries" --> GRAF
  ING -- "time sync msg" --> BROKER
  CLI -- "cmd/indicator, cmd/buzzer, cmd/alarm" --> BROKER
  BROKER -- "cmd/+ and time" --> WIFI
  BROKER -- "ack" --> CLI
```

**Return path (control).** Command client → broker (`cmd/+`) → board CommTask → ControlTask → output → ack → broker → command client and ingestion (the ack is also logged). Grafana **never** sends commands; it only visualizes (`H-F1 p.2`, `H-RC p.5`).

**Deployment (assumption A-3).** The broker, InfluxDB, Grafana, and the ingestion service run in Docker Compose on a team laptop on the same private Wi-Fi network as the board (for example, a phone hotspot).

---

## 5. Firmware design

### 5.1 Task set

| Task | Responsibility | Priority (0 = idle, max 6) | Period / trigger | Stack estimate | Handout |
|---|---|---|---|---|---|
| **ControlTask** | Semantic command validation, priority rule, owns **all** outputs (LED, buzzer), button handling, local-feedback patterns, actual-state readback, builds acks | **5** | Event-driven (notification + queue), 10 ms max wait for pattern timing | 384 words (1.5 KB) | `H-FW p.4` |
| **MotionTask** | ICM20608 at 50 Hz: tilt, vibration RMS, peak, gyro magnitude, `SHOCK`/`TILT` detection | **4** | Data-ready notification from `ICM_INT` (PG12, EXTI12) at a 50 Hz output data rate. Fallback: `vTaskDelayUntil` 20 ms | 384 words (1.5 KB) | `H-FW p.4` |
| **SensorTask** | AP3216C every 1 s (I2C2), AHT21 "AHT10" every 2 s (sole owner of the soft-I2C bus), threshold events, **builds the 5 s aggregated telemetry record** with `seq` and timestamp | **3** | `vTaskDelayUntil` 1000 ms | 384 words (1.5 KB) | `H-FW p.4` (1–5 s) |
| **CommTask** | Wi-Fi + MQTT state machine, publish telemetry/events/status/acks, subscribe to commands, JSON parse, reconnect with backoff | **2** | Event loop: `MQTT_ProcessLoop` with 50 ms timeout. Telemetry drained as available (5 s cadence) | 1536 words (6 KB) | `H-FW p.4` |
| **DisplayTask** | LCD pages (summary / env / motion / network) | **1** | 500 ms | 512 words (2 KB) | `H-HW p.3` |
| **HealthTask** | Heartbeat check, IWDG feed, stack high-water marks, heap minimum, run-time stats | **1** | 1000 ms | 256 words (1 KB) | `H-FW p.4`, `H-VE p.6` |
| Timer service (kernel) | Software timers: local-override expiry, debounce | **6** (`configTIMER_TASK_PRIORITY`) | — | 256 words | — |

**Why these priorities.**
- Control is highest among application tasks because a human is waiting for the LED or buzzer response, and its bursts are short.
- Motion is next because a 50 Hz sampling period is sensitive to jitter.
- Comm is deliberately **below** both sensor tasks so that blocking network I/O or a reconnect storm can never starve sensing (`H-FW p.4`: "reconnect without permanently blocking sensing").
- Display and Health are best-effort.

**Stack estimates** are initial and are validated with `uxTaskGetStackHighWaterMark()`. Target: ≥ 20 % headroom after the 30-minute run (NFR-7).

**Memory budget (to confirm in M1).** The STM32F407ZG has 1 MB Flash and 192 KB SRAM, of which 64 KB is CCM (ST datasheet; part number from IMG-1). Plan:
- `configTOTAL_HEAP_SIZE` = 48 KB with `heap_4`.
- About 8 KB of the heap holds `qTelemetry`.
- MQTT TX and RX buffers are static, 1 KB each.
- DMA buffers stay **out of CCM**, which DMA cannot reach.

> **If Wi-Fi Path 1 is chosen (§6),** add lwIP `tcpip_thread` (P3) and a Wi-Fi RX task (P3), then re-balance the priorities.

### 5.2 Inter-task communication: what is used and why

| Object | Type | Producer → consumer | Why this mechanism |
|---|---|---|---|
| `qTelemetry` | Queue, 60 × `telemetry_rec_t` (~128 B), holding 5 min of records | SensorTask → CommTask | Decouples sensing from the network. Buffers through outages. **Drop-oldest** on overflow (receive one, then send) with a `dropped` counter that is reported |
| `qControlIn` | Queue, 8 × tagged union {CMD, EVENT} | CommTask (parsed cmd), Sensor/MotionTask (events) → ControlTask | Gives ControlTask one serialized input, so commands and events can never race on output state |
| `qOutbound` | Queue, 8 × tagged union {ACK, EVENT, STATE_CHANGE} | ControlTask → CommTask | Acks and events go out through the single network owner |
| Button bits | **Direct-to-task notification** (`xTaskNotifyFromISR`, `eSetBits`) | EXTI ISR → ControlTask | Lightest ISR→task signal. One bit per button. Debounce happens in the task, not the ISR |
| Queue wake bit | Task notification (`BIT_QUEUE`) | Any `qControlIn` producer → ControlTask | ControlTask blocks on one notification wait and still wakes immediately for queued items |
| `mbMotionStats` | Length-1 queue "mailbox" (`xQueueOverwrite`/`xQueuePeek`) | MotionTask → SensorTask | Latest-value semantics. SensorTask only needs the most recent 1 s window stats when it builds a 5 s record |
| `mbSnapshot` | Mailbox | SensorTask → DisplayTask, HealthTask | Readers never block the writer |
| `mbOutputState` | Mailbox | ControlTask → CommTask (status), DisplayTask | Publishes the **actual** output state from its single owner, so outputs need no mutex |
| `mtxI2C2` | Mutex (priority inheritance) | SensorTask (AP3216C), MotionTask (ICM-20608) on hardware I2C2 (SCH-5) | Bus transactions must be atomic. Priority inheritance prevents MotionTask from being blocked by an inversion. The AHT21's soft-I2C bus (PE0/PE1) has only one user, SensorTask, so it needs no mutex. The LCD is on FSMC, not I2C |
| `mtxLog` | Mutex | All tasks | Keeps diagnostic lines on the debug UART from interleaving |
| `mtxSPI2` | Mutex (priority inheritance) | CommTask (RW007 frames) and the settings writer (W25Q128). **Required:** SCH-5 puts both chips on SPI2 with separate chip selects (PF10, PB12) | A Flash write must never interleave with a Wi-Fi frame. Hold the mutex for one transaction (CS low → CS high), never across a Flash erase wait |
| `egNet` | Event group: `WIFI_UP`, `MQTT_UP`, `TIME_VALID` | CommTask → Control, Display, Sensor | Many readers need the same connection state. Bits are cheap to test without blocking |
| `egAlive` | Event group: one heartbeat bit per task | Every task → HealthTask | HealthTask feeds the IWDG only when **all** tasks have checked in within 2 s, which catches a hung task |
| I2C completion | Task notification from `HAL_I2C_MemRxCpltCallback` | ISR → current bus owner | Avoids busy-waiting during interrupt-driven I2C transfers (`H-FW p.4`: prefer RTOS mechanisms over busy waiting) |

### 5.3 Task communication diagram

```mermaid
flowchart TB
  ISRB(["EXTI ISR<br/>buttons"])
  ISRI(["I2C IRQ<br/>transfer done"])
  ISRM(["EXTI12 ISR<br/>ICM data-ready"])

  MOT["MotionTask P4<br/>20 ms"]
  SEN["SensorTask P3<br/>1000 ms"]
  CTL["ControlTask P5<br/>event-driven"]
  COM["CommTask P2<br/>MQTT loop"]
  DSP["DisplayTask P1<br/>500 ms"]
  HLT["HealthTask P1<br/>1000 ms"]

  qTel[["qTelemetry x60"]]
  qIn[["qControlIn x8"]]
  qOut[["qOutbound x8"]]
  mbM[("mbMotionStats")]
  mbS[("mbSnapshot")]
  mbO[("mbOutputState")]
  I2C{{"mtxI2C2"}}
  SPI{{"mtxSPI2"}}
  EGN{{"egNet bits"}}
  EGA{{"egAlive bits"}}

  ISRB -- "notify bits" --> CTL
  ISRI -- "notify" --> SEN
  ISRI -- "notify" --> MOT
  ISRM -- "notify" --> MOT
  MOT -. "take/give" .-> I2C
  SEN -. "take/give" .-> I2C
  COM -. "take/give" .-> SPI
  CTL -. "settings save" .-> SPI
  MOT -- "overwrite" --> mbM
  mbM -- "peek" --> SEN
  MOT -- "SHOCK/TILT" --> qIn
  SEN -- "DOOR/TEMP/RH events" --> qIn
  SEN -- "5 s record" --> qTel
  SEN -- "overwrite" --> mbS
  qTel --> COM
  COM -- "parsed cmd" --> qIn
  qIn --> CTL
  CTL -- "ack, event, state" --> qOut
  CTL -- "overwrite" --> mbO
  qOut --> COM
  mbS --> DSP
  mbO --> DSP
  mbO --> COM
  COM -- "set/clear" --> EGN
  EGN --> CTL
  EGN --> DSP
  EGN --> SEN
  MOT & SEN & CTL & COM & DSP -- "heartbeat" --> EGA
  EGA --> HLT
```

### 5.4 Sampling and timing plan

| Signal | Sample period | Processing | Published as | Handout |
|---|---|---|---|---|
| Temperature, RH (AHT10) | 2 s (the trigger-to-read conversion wait uses `vTaskDelay`, not a busy loop) | Mean over the 5 s window | `temperature_c`, `humidity_pct` | `H-FW p.4` (1–5 s) |
| Ambient light (AP3216C) | 1 s | Mean, plus the door-open state machine | `light_lux`, `door_open` | 1–5 s |
| Proximity (AP3216C) | 1 s | Last value and window maximum (catches brief hand passes) | `proximity`, `proximity_max` | 1–5 s |
| Accel/gyro (ICM20608) | 20 ms (50 Hz) | 1 s windows: vibration RMS (\|a\| − 1 g), peak, low-pass tilt, gyro magnitude | Last raw sample + derived values + `shock_count` | "Motion may require a shorter interval" |
| Telemetry publish | 5 s | One aggregated record | `bca182/[GROUP-ID]/telemetry` | 5–10 s |
| Status heartbeat | 30 s + on change | — | `status` (retained) | — |

Actual periods are **measured** (tick deltas logged; T-RTOS-02/03), not just configured (`H-FW p.4`: "document actual scheduling periods and test their behavior").

### 5.5 FreeRTOS configuration essentials

| Setting | Value | Reason |
|---|---|---|
| Port | `GCC/ARM_CM4F` + `heap_4` | Cortex-M4F with FPU. `heap_4` coalesces free blocks |
| `configTICK_RATE_HZ` | 1000 | 1 ms resolution for 20 ms motion periods |
| `configMAX_PRIORITIES` | 7 | Matches §5.1 |
| `configCHECK_FOR_STACK_OVERFLOW` | 2 | Catches stack overflow with the hook → fault log |
| `configUSE_MALLOC_FAILED_HOOK` | 1 | Fault log on heap exhaustion |
| `configUSE_TRACE_FACILITY`, `configGENERATE_RUN_TIME_STATS` | 1 | `vTaskList` / run-time stats as evidence (T-RTOS-01) |
| `configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY` | 5 | Any ISR that calls `...FromISR` must have NVIC priority ≥ 5 (numerically). NVIC priority group 4 |
| `configASSERT` | Enabled → log + halt in debug builds | |
| HAL timebase | **TIM6 or TIM7, not SysTick** | FreeRTOS owns SysTick |
| `HAL_Delay` in tasks | Forbidden. Use `vTaskDelay` | Avoids busy waiting |

### 5.6 Startup and default state

1. HAL init → clock config. **Run from HSI → PLL first**, so the first build does not depend on the unknown HSE crystal frequency (OQ-6). Then UART diagnostics, and print the reset cause from `RCC->CSR`.
2. All outputs are driven **OFF**: LED off, buzzer off.
3. Init each peripheral with ≤ 3 retries. On failure: set the fault bit, mark the sensor `ok=false`, and **continue in degraded mode**. One dead sensor must not stop the system.
4. Create queues, mutexes, event groups, and tasks. Start the scheduler.
5. ControlTask enters **AUTO** mode: the indicator shows system status, the alarm is **armed**, and the buzzer is silent.
6. **Never restore "buzzer on" after a reset.** Retained command messages are **rejected** (§7.5), so a stale command cannot re-actuate after a reconnect.

### 5.7 Error handling

| Fault | Detection | Response | Reported as |
|---|---|---|---|
| Sensor init failure | HAL status / ID-register check | 3 retries, then degraded mode. Retry every 30 s | `fault_bits`, `sensor_ok.*=false` |
| Sensor read error / busy | HAL status, device status bits, plausibility range (e.g. RH 0–100, T −40–85 °C) | Skip the sample, increment the error counter. After 5 consecutive errors, **I2C bus recovery** (9 SCL clocks + peripheral re-init) | `sensor_err` counters, `I2C_RECOVERED` bit |
| Stale data | No new sample for > 3 periods | Telemetry field set to `null`, not to a repeated value | `null` field + fault bit |
| Queue full | Send fails | Drop oldest, increment `dropped` | `dropped` in telemetry |
| Wi-Fi/MQTT failure | Driver/MQTT return codes, keepalive | Backoff state machine (§5.8). Sensing continues | `status`, LWT, `egNet` |
| Invalid command | Validation pipeline (§7.5) | Reject, keep outputs unchanged | Ack `rejected` + reason |
| Hung task | Missing `egAlive` bit | IWDG reset (~4 s) | `reset_cause=IWDG` in the next status |
| Stack overflow / malloc failure / HardFault | FreeRTOS hooks, fault handler | Log registers/task name, then reset | Serial + `reset_cause` |

### 5.8 Wi-Fi/MQTT reconnection behaviour

```mermaid
stateDiagram-v2
  [*] --> NET_INIT
  NET_INIT --> WIFI_JOIN: module init OK
  NET_INIT --> BACKOFF: init failed
  WIFI_JOIN --> MQTT_CONNECT: IP acquired
  WIFI_JOIN --> BACKOFF: join timeout 15 s
  MQTT_CONNECT --> ONLINE: CONNACK, subscribed, status online published
  MQTT_CONNECT --> BACKOFF: refused or timeout 10 s
  ONLINE --> MQTT_CONNECT: keepalive or socket error, link still up
  ONLINE --> WIFI_JOIN: Wi-Fi link lost
  BACKOFF --> WIFI_JOIN: delay 1, 2, 4, 8, 16, 30 s plus jitter
  BACKOFF --> NET_INIT: 5 consecutive failures, hard-reset module
```

- **Sensing never waits for the network.** SensorTask only does `xQueueSend(qTelemetry, …, 0)`, a zero-timeout send.
- MQTT keepalive is 30 s. The LWT is registered at CONNECT (§7.3).
- On every (re)connect: re-subscribe, publish retained `online` status, then **flush buffered telemetry at ≤ 5 msg/s** with the original `seq` and timestamps, so the backlog cannot flood the broker.
- Local control keeps working while offline: buttons → LED/buzzer (T-REC-01).

---

## 6. Wi-Fi module analysis

### 6.1 What the photos and the schematic show

| Fact | Value | Source |
|---|---|---|
| Module | **RW007**, label "RT-Thread RW007 FC584A A6E44A C745BB22" | IMG-4 |
| Manufacturer text | 上海睿赛德电子科技有限公司 (Shanghai RT-Thread Electronic Technology Co., Ltd.) | IMG-4 |
| Antenna | PCB trace antenna beside the module | IMG-4 |
| **Host interface** | **SPI** on the MCU's **SPI2**: SCK PB13, MISO PC2, MOSI PC3, CS PF10 (`GPIO_SPI2_CS1`), INT/BUSY PG11, RST PG15 | SCH-10 (module pins), SCH-5 (MCU side), BSP `Kconfig` |
| Module pin names | `CLK/RX/BOOT0`, `MOSI/TX`, `nCS/BOOT1`, `MISO`, `INT/BUSY`, `nRST`. The module also has a UART mode, but its RX/TX share the SPI pins | SCH-10 |
| Can UART/AT mode be used on this board? | **Not with a hardware USART.** The module's TX/RX land on PB13 and PC3, and the STM32F407 alternate-function table gives neither pin a USART TX/RX function. Only a bit-banged UART could reach them, which is not a sound basis for the project | SCH-10, SCH-5; ST STM32F407 datasheet AF table |
| Bus sharing | SPI2 also carries the **W25Q128** Flash (CS PB12), hence `mtxSPI2` (§5.2) | SCH-5, SCH-7 |
| What the module does in SPI mode | It is a **Wi-Fi NIC**: it passes raw Ethernet frames over SPI, and the **host runs the TCP/IP stack** (lwIP). The vendor driver hands received frames to RT-Thread's WLAN framework, which feeds lwIP | `RT-Thread-packages/rw007`: `README.md` (dependency list includes LWIP), `src/spi_wifi_rw007.c` (`rt_wlan_dev_report_data`) |
| Vendor driver | `RT-Thread-packages/rw007`, **Apache-2.0**. Core is one file (`src/spi_wifi_rw007.c`, ~40 KB) plus an STM32 port example (`example/rw007_stm32_port.c`) | GitHub repository metadata |

### 6.2 Why this is still the top risk
- The handout says outright that "a driver supplied for a different software environment must not be assumed compatible with STM32Cube" (`H-HW p.3`).
- The vendor driver is written against **RT-Thread** APIs (SPI device framework, PIN framework, WLAN framework, threads). Porting it means replacing every one of those with HAL + FreeRTOS equivalents.
- Because the module is a NIC, the host also needs **lwIP** (STM32Cube middleware) running under FreeRTOS, plus a custom `netif` that sends and receives frames through the ported SPI protocol.
- **What changed in v0.2:** the interface is no longer unknown. The work is now a defined port, not a guess. It is still the largest single piece of work in the project.

### 6.3 Driver/porting options

| Path | When it applies | Work | Effort | Risk |
|---|---|---|---|---|
| **1. Native SPI host protocol** (port the vendor's host driver + lwIP) — **the path this board's wiring dictates** | ✔ Applies: the RW007 is wired to SPI2 (SCH-10) | Port `spi_wifi_rw007.c` from RT-Thread APIs to HAL SPI (+ DMA) and FreeRTOS. Integrate **lwIP** (STM32Cube middleware) with FreeRTOS `sys_arch`. Write a `netif` around the ported frame send/receive. Sockets → `net_if` → coreMQTT | **High** (~2–3 weeks) | Protocol is documented only by the RT-Thread source. Apache-2.0 licence must be acknowledged in the README and report. lwIP tuning and memory (§5.1 budget) |
| **2. AT-command mode over UART** | ✘ **Not reachable** with this wiring: the module's UART pins land on PB13/PC3, which have no USART TX/RX function (§6.1) | — | — | Kept in the table only to record why it was ruled out |
| **3. External UART Wi-Fi module on PMOD2** (PMOD2 = **USART3**: TXD PB10, RXD PB11, CTS PD11, RTS PD12; SCH-5) | Path 1 fails by the spike deadline | AT parser task + TCP-socket transport behind `net_if` (an external AT module runs its own TCP/IP stack, so no lwIP is needed) | Medium (~1 week) | **Needs instructor approval.** The handout says "use onboard Wi-Fi for MQTT" (`H-HW p.3`) |
| **4. Serial-to-MQTT bridge** (board ↔ debug UART ↔ PC bridge script ↔ broker) | Last resort, to keep the rest of the system demonstrable | A PC script forwards frames both ways. Same MQTT contract | Low | Not wireless. Must be documented as a limitation. **Instructor approval** needed |

**Design rule that keeps every path open.** Hide the transport behind a `net_if` interface (`connect / send / recv / is_up`) and use **coreMQTT** (FreeRTOS LTS library, MIT licence, transport-agnostic) plus **coreJSON** (no `malloc`). The MQTT layer, the JSON contract, and every task above them stay identical whichever path wins.

> **v0.3 decision (2026-12-14): Path 4, with the MQTT client kept on the board.** The deadline is 2026-12-15, so Path 1 (2–3 weeks) cannot fit.
> - The board runs **coreMQTT itself**: CONNECT with credentials, LWT, SUBSCRIBE, QoS 1, keep-alive, and reconnect with 1–30 s backoff.
> - Only the physical link changes. `firmware/src/link.c` implements the coreMQTT `TransportInterface_t` over USART1 (ST-LINK VCP) with a line protocol (`~O`/`~U`/`~D`/`~C`/`~M<base64>`).
> - `bridge/serial_link.py` is a byte pipe to the broker's TCP port. It does not parse MQTT.
> - Swapping in an RW007 + lwIP socket transport later changes only `link.c`. The topics, payloads and tasks stay the same.
> - Instructor to be informed (OQ-16). Recorded as a justified limitation in the README and `tests/test_matrix.md`.

### 6.4 Decision flow

```mermaid
flowchart TD
  A["HW1.1 schematic (SCH-10):<br/>RW007 on SPI2 ✔"] --> P1["Path 1: port rw007 SPI driver<br/>+ lwIP netif under FreeRTOS"]
  P1 --> S1{"Step 1: module answers<br/>over SPI after reset?"}
  S1 -- "no" --> X
  S1 -- "yes" --> S2{"Step 2: joins the AP,<br/>DHCP gives an IP?"}
  S2 -- "no" --> X
  S2 -- "yes" --> G{"Step 3: TCP connect to broker<br/>by spike deadline?"}
  G -- "yes" --> OK["coreMQTT over net_if"]
  G -- "no" --> X["Ask instructor for approval"]
  X --> P3["Path 3: external UART<br/>Wi-Fi module on PMOD2"]
  X --> P4["Path 4: serial-to-MQTT<br/>bridge on PC"]
```

**Spike deadline.** The Wi-Fi spike starts right after M2 (§13). If no TCP connection to the broker exists by the end of the spike window (suggested: 7 working days), trigger the fallback request.

### 6.5 Network assumptions
- University Wi-Fi may use captive portals or WPA2-Enterprise, which the module path may not support. **Plan on a WPA2-PSK phone hotspot or a private router** for development and the demo (OQ-11).
- Credentials live only in a git-ignored `secrets.h` (or `secrets.ini` with `build_flags`). The repo ships `secrets.example.h` with `<WIFI-SSID>`, `<WIFI-PASSWORD>`, `<MQTT-USER>`, `<MQTT-PASSWORD>`.

---

## 7. MQTT contract

### 7.1 Topics

`[GROUP-ID]` is lowercase `[a-z0-9-]`, assigned per group. It must never contain `+`, `#`, or `/`.

| Topic | Direction | QoS | Retain | Publisher → subscriber | Content |
|---|---|---|---|---|---|
| `bca182/[GROUP-ID]/telemetry` | Device → cloud | 1 | No | Board → ingestion | 5 s aggregated measurements |
| `bca182/[GROUP-ID]/event` | Device → cloud | 1 | No | Board → ingestion | Discrete events (`SHOCK`, `TILT`, `DOOR_OPEN`, …) |
| `bca182/[GROUP-ID]/status` | Device → cloud | 1 | **Yes** | Board (+ broker LWT) → ingestion, client | Online/offline, requested vs actual state, faults |
| `bca182/[GROUP-ID]/ack` | Device → cloud | 1 | No | Board → client, ingestion | Command result |
| `bca182/[GROUP-ID]/cmd/indicator` | Cloud → device | 1 | **Must not** | Client → board | LED mode |
| `bca182/[GROUP-ID]/cmd/buzzer` | Cloud → device | 1 | Must not | Client → board | Beep / silence / locate |
| `bca182/[GROUP-ID]/cmd/alarm` | Cloud → device | 1 | Must not | Client → board | Arm / disarm |
| `bca182/[GROUP-ID]/time` | Cloud → device | 0 | No | Ingestion (time publisher) → board | Epoch time for RTC sync (§8.3) |

The board subscribes to `bca182/[GROUP-ID]/cmd/+` and `bca182/[GROUP-ID]/time`.

**Why QoS 1 for telemetry.** A broker only queues messages for an offline persistent subscriber (the ingestion service) when they are QoS ≥ 1, which gives the ingestion-down recovery test (T-REC-03). Duplicates are harmless because `seq` + `boot_id` + timestamp make writes idempotent.

**Board-side resend (v0.3, after test F-03).** The board connects with a clean session, so the broker never resends the board's unacknowledged publishes. CommTask therefore keeps up to 8 telemetry records and events in RAM until their PUBACK arrives. When the link drops, it puts them back at the front of `qTelemetry` / `qOutbound` and publishes them again after reconnect. This matters when the bridge dies without telling the board (half-open link): the board only notices after the keep-alive timeout (~30 s), and before this change the 7 records sent in that window were lost.

### 7.2 Telemetry (`v` = 1)

| Field | Type | Unit | Required | Notes |
|---|---|---|---|---|
| `v` | int | — | ✔ | Schema version = 1 |
| `device_id` | string | — | ✔ | e.g. `spark-[GROUP-ID]-01` |
| `boot_id` | uint32 | — | ✔ | Random at boot (hardware RNG). Separates `seq` runs |
| `seq` | uint32 | — | ✔ | +1 per record. Used for gap detection |
| `timestamp` | int64 | ms since epoch (UTC) | ✔ | Window end time. Only meaningful if `time_valid` |
| `time_valid` | bool | — | ✔ | `true` once the RTC is synced |
| `uptime_ms` | uint32 | ms | ✔ | Monotonic tick-based time |
| `window_ms` | int | ms | ✔ | 5000 |
| `temperature_c` | float or null | °C | ✔ | Window mean |
| `humidity_pct` | float or null | %RH | ✔ | Window mean |
| `light_lux` | float or null | lux | ✔ | Window mean |
| `proximity` / `proximity_max` | int or null | counts | ✔ | Last value / window maximum |
| `accel_g` | object {x,y,z} | g | ✔ | Last raw sample, board frame per "Y↑ X→" silkscreen |
| `gyro_dps` | object {x,y,z} | °/s | ✔ | Last raw sample |
| `vib_rms_g`, `peak_g` | float | g | ✔ | Over the window |
| `tilt_deg` | float | ° | ✔ | Angle from the rest vector |
| `door_open` | bool | — | ✔ | |
| `shock_count` | int | — | ✔ | Shocks within the window |
| `sensor_ok` | object {aht10, ap3216c, icm20608} | bool | ✔ | |
| `dropped` | uint32 | — | ✔ | Cumulative queue drops |

```json
{
  "v": 1, "device_id": "spark-[GROUP-ID]-01", "boot_id": 2894017733, "seq": 1234,
  "timestamp": 1765180800000, "time_valid": true, "uptime_ms": 6170000, "window_ms": 5000,
  "temperature_c": 27.4, "humidity_pct": 63.1,
  "light_lux": 3.2, "proximity": 140, "proximity_max": 512,
  "accel_g": {"x": 0.012, "y": -0.020, "z": 0.991},
  "gyro_dps": {"x": 0.31, "y": -0.12, "z": 0.04},
  "vib_rms_g": 0.004, "peak_g": 0.031, "tilt_deg": 1.2,
  "door_open": false, "shock_count": 0,
  "sensor_ok": {"aht10": true, "ap3216c": true, "icm20608": true},
  "dropped": 0
}
```
*(Example values are illustrative only. They are not measurements.)* Expected size is about 520 B, so the MQTT buffer is 1 KB.

### 7.3 Status and LWT (retained)

| Field | Type | Notes |
|---|---|---|
| `v`, `device_id`, `boot_id`, `timestamp`, `time_valid` | as above | |
| `online` | bool | `false` in the LWT |
| `reason` | string | `boot`, `reconnect`, `heartbeat`, `change`, `lwt` |
| `fw` | string | Firmware semver |
| `uptime_s` | int | |
| `reset_cause` | string | `POR`, `PIN`, `IWDG`, `SW`, `BOR`, … |
| `requested` | object | Last accepted request per output + `source` (`remote` / `local` / `auto`) + `cmd_id` |
| `actual` | object | `indicator`, `buzzer`, `alarm_armed`, `owner` (`AUTO` / `REMOTE` / `LOCAL`), `override_s_left` |
| `fault_bits` | uint32 | See §5.7 |

```json
{
  "v": 1, "device_id": "spark-[GROUP-ID]-01", "boot_id": 2894017733,
  "online": true, "reason": "change", "fw": "0.3.0", "uptime_s": 6170,
  "reset_cause": "POR", "timestamp": 1765180801000, "time_valid": true,
  "requested": {"indicator": "BLINK", "alarm_armed": true, "source": "remote", "cmd_id": "c-0007"},
  "actual": {"indicator": "BLINK", "buzzer": "OFF", "alarm_armed": true, "owner": "REMOTE", "override_s_left": 0},
  "fault_bits": 0
}
```

LWT, registered at CONNECT (QoS 1, retained):
```json
{"v": 1, "device_id": "spark-[GROUP-ID]-01", "online": false, "reason": "lwt"}
```

### 7.4 Commands

All commands share an envelope: `v` (=1), `cmd_id` (1–32 chars `[A-Za-z0-9_-]`, unique per command), `device_id` (must match).

| # | Topic suffix | Body fields | Allowed values | Effect |
|---|---|---|---|---|
| C1 | `cmd/indicator` | `mode` (req.), `blink_ms` (opt.) | `mode` ∈ {`OFF`, `ON`, `BLINK`, `AUTO`}. `blink_ms` 100–2000, only with `BLINK` | Sets the LED mode. `AUTO` returns the LED to status display |
| C2 | `cmd/buzzer` | `action` (req.), `duration_ms` (req. for `BEEP`) | `action` ∈ {`BEEP`, `SILENCE`, `LOCATE`}. `duration_ms` 50–2000 | `BEEP` once. `LOCATE` = 3 short chirps. `SILENCE` stops any alarm/reminder |
| C3 | `cmd/alarm` | `armed` (req.) | `true` / `false` | Enables or disables buzzer feedback for `SHOCK`/`TILT`/`TEMP_HIGH`/`RH_HIGH` alarms and door reminders |

```json
{"v": 1, "cmd_id": "c-0007", "device_id": "spark-[GROUP-ID]-01", "mode": "BLINK", "blink_ms": 250}
```
```json
{"v": 1, "cmd_id": "c-0008", "device_id": "spark-[GROUP-ID]-01", "action": "BEEP", "duration_ms": 500}
```
```json
{"v": 1, "cmd_id": "c-0009", "device_id": "spark-[GROUP-ID]-01", "armed": false}
```

**Ack** (`bca182/[GROUP-ID]/ack`):

| Field | Type | Notes |
|---|---|---|
| `v`, `device_id`, `timestamp`, `time_valid` | as above | |
| `cmd_id` | string or null | `null` if it could not be extracted |
| `command` | string | `indicator` / `buzzer` / `alarm` / `unknown` |
| `result` | string | `accepted` / `rejected` |
| `reason` | string or null | Rejection code (§7.5). `null` if accepted |
| `requested` | object | The request as parsed (echo) |
| `actual` | object | **Read back from hardware state after applying**, not copied from the request |
| `apply_ms` | int | Device time from command dequeue to output applied |

```json
{
  "v": 1, "device_id": "spark-[GROUP-ID]-01", "cmd_id": "c-0007", "command": "indicator",
  "result": "accepted", "reason": null,
  "requested": {"mode": "BLINK", "blink_ms": 250},
  "actual": {"indicator": "BLINK", "buzzer": "OFF", "alarm_armed": true, "owner": "REMOTE"},
  "apply_ms": 2, "timestamp": 1765180805123, "time_valid": true
}
```
```json
{
  "v": 1, "device_id": "spark-[GROUP-ID]-01", "cmd_id": "c-0010", "command": "indicator",
  "result": "rejected", "reason": "LOCAL_OVERRIDE",
  "requested": {"mode": "ON"},
  "actual": {"indicator": "BLINK", "buzzer": "OFF", "alarm_armed": true, "owner": "LOCAL"},
  "apply_ms": 0, "timestamp": 1765180811000, "time_valid": true
}
```

### 7.5 Validation and rejection rules (applied in this order; first failure wins)

| Step | Where | Check | Reject code |
|---|---|---|---|
| 1 | CommTask | Payload ≤ 256 B | `PAYLOAD_TOO_LARGE` |
| 2 | CommTask | MQTT `retain` flag is 0 (stale commands must not actuate) | `RETAINED` |
| 3 | CommTask | Valid JSON (coreJSON validate) | `MALFORMED_JSON` |
| 4 | CommTask | `v == 1`, `cmd_id` present and well-formed | `BAD_VERSION` / `MISSING_FIELD` |
| 5 | ControlTask | `device_id` matches this board | `WRONG_DEVICE` |
| 6 | ControlTask | Required fields present with correct JSON types. **No unknown keys** | `MISSING_FIELD` / `BAD_TYPE` / `UNKNOWN_FIELD` |
| 7 | ControlTask | Enum membership and numeric ranges (§7.4) | `UNKNOWN_VALUE` / `OUT_OF_RANGE` |
| 8 | ControlTask | `cmd_id` not among the last 16 seen | `DUPLICATE_ID` (no re-execution) |
| 9 | ControlTask | Rate ≤ 5 commands/s and ≤ 30/min | `RATE_LIMITED` |
| 10 | ControlTask | Priority rule (§7.6) | `LOCAL_OVERRIDE` |
| — | Both | Every rejection is acked (if `cmd_id` is unknown, `cmd_id: null`), logged on serial, and **leaves outputs unchanged** | — |

**Authorization (`H-MQ p.4`, `H-FW p.4`).**
- The broker requires a username and password. No anonymous access.
- A Mosquitto **ACL** lets only the command-client account publish `cmd/+`, and only the board account publish `telemetry`, `event`, `status`, and `ack`.
- The device additionally checks `device_id`.
- The broker is never exposed publicly.

### 7.6 Requested vs actual state, and the button-vs-remote priority rule

- **Requested state:** the last *accepted* request for each output, with its source (`remote` / `local` / `auto`) and `cmd_id`.
- **Actual state:** what the hardware is doing, read back from ControlTask's output driver after it applies the request (e.g. GPIO output register / timer state). It is reported in every ack and status message. The two can differ: for example, an `ON` request with the actual state still `BLINK` because the request was rejected or an alarm pattern is pre-empting it.

**Priority rule: "physical presence wins, safe direction always allowed"**

1. **Safety-reducing commands are always accepted from any source:** `indicator OFF`, `buzzer SILENCE`.
2. A **button press** (LEFT = cycle indicator mode, RIGHT = silence) moves ownership to **LOCAL** for `LOCAL_HOLD_S = 60 s`. The timer restarts on each press.
3. While LOCAL: remote commands that would *raise* or *change* an output (`ON`, `BLINK`, `BEEP`, `LOCATE`, `AUTO`, `armed:true`) are **rejected with `LOCAL_OVERRIDE`** and acked.
4. LOCAL ends after 60 s without button activity, or on a DOWN long-press (3 s). Ownership then returns to **AUTO**.
5. Outside LOCAL, the **last accepted command wins** (REMOTE). `mode: AUTO` hands control back to the scenario logic.

```mermaid
stateDiagram-v2
  [*] --> AUTO: boot, outputs OFF then AUTO
  AUTO --> REMOTE: remote command accepted
  REMOTE --> REMOTE: newer remote command accepted
  REMOTE --> AUTO: remote mode AUTO
  AUTO --> LOCAL: button press
  REMOTE --> LOCAL: button press
  LOCAL --> LOCAL: button press, restart 60 s hold
  LOCAL --> AUTO: 60 s idle or DOWN long-press
  note right of LOCAL
    Remote raise or change is rejected as LOCAL_OVERRIDE.
    Remote OFF and SILENCE are always accepted.
  end note
```

### 7.7 Command round trip (latency measurement points)

```mermaid
sequenceDiagram
  autonumber
  participant U as Command client
  participant B as MQTT broker
  participant C as CommTask
  participant K as ControlTask
  participant H as LED or buzzer
  participant I as Ingestion
  Note over U: t0 = publish timestamp
  U->>B: PUBLISH cmd/indicator QoS1
  B->>C: deliver
  C->>C: size, retain, JSON checks
  C->>K: qControlIn + notify
  K->>K: semantic checks + priority rule
  K->>H: apply output
  K->>K: read back actual state
  K->>C: qOutbound ack
  C->>B: PUBLISH ack QoS1
  B->>U: ack
  Note over U: t1 = ack receipt, RTT = t1 - t0
  B->>I: ack logged to InfluxDB
```

`tools/cmd_client.py` records `t0`, `t1`, and `cmd_id` to CSV for the ≥ 10 latency trials (T-LAT). Both timestamps come from the same PC clock, so no clock sync is needed. The device-side `apply_ms` in the ack separates on-board time from network time.

**Transport security note.** Plain MQTT on 1883 over a private network, with authentication, is the baseline. TLS (8883) is adopted only if the chosen Wi-Fi path provides it cheaply. Otherwise this is documented as a limitation and mitigated with the private network, unique credentials, and the ACL.

---

## 8. Data and monitoring

### 8.1 Stack choice
InfluxDB **2.7 OSS** (Docker). Org `<INFLUX-ORG>`, bucket `bca182`, 30-day retention. Grafana queries with Flux. The token is a placeholder in `.env.example` and never committed. *(If the course standardizes on InfluxDB 3, only the ingestion writer and the panel queries change; the schema below stays the same.)*

### 8.2 Schema

| Measurement | Tags (low cardinality) | Fields (type, unit) | Source topic |
|---|---|---|---|
| `env` | `device_id`, `group_id`, `ts_source` | `temperature_c` (float, °C), `humidity_pct` (float, %RH) | telemetry |
| `light` | same | `light_lux` (float, lux), `proximity` (int, counts), `proximity_max` (int, counts), `door_open` (bool) | telemetry |
| `motion` | same | `ax_g`, `ay_g`, `az_g` (float, g), `gx_dps`, `gy_dps`, `gz_dps` (float, °/s), `vib_rms_g`, `peak_g` (float, g), `tilt_deg` (float, °), `shock_count` (int) | telemetry |
| `device` | same | `seq` (int), `boot_id` (int), `uptime_ms` (int), `dropped` (int), `aht10_ok`, `ap3216c_ok`, `icm20608_ok` (bool), `dev_ts_ms` (int), `skew_ms` (int) | telemetry |
| `event` | `device_id`, `group_id`, `type` | `value` (float), `unit` (string), `seq` (int) | event |
| `connectivity` | `device_id`, `group_id` | `online` (int 0/1), `reason` (string), `reset_cause` (string), `fault_bits` (int), `uptime_s` (int) | status |
| `control_state` | `device_id`, `group_id` | `indicator_req`, `indicator_act`, `buzzer_act`, `owner` (string), `alarm_armed_req`, `alarm_armed_act` (bool) | status + ack |
| `command` | `device_id`, `group_id`, `command`, `result`, `reason` | `cmd_id` (string field, to avoid tag-cardinality growth), `apply_ms` (int) | ack |
| `ingest_health` | `instance` | `rx_total`, `rx_invalid`, `write_ok`, `write_fail`, `buffered` (int) | ingestion itself |

**Signal-to-field traceability** (the report must state the signal, its sampling interval, its timestamp source, and its InfluxDB field; `H-TS p.5`):

| Measured signal | Sampled every | Logged every | Timestamp source | InfluxDB field |
|---|---|---|---|---|
| Temperature | 2 s | 5 s (mean) | Device RTC at window end, if `time_valid`; else ingestion receive time | `env.temperature_c` |
| Relative humidity | 2 s | 5 s (mean) | same | `env.humidity_pct` |
| Ambient light | 1 s | 5 s (mean) | same | `light.light_lux` |
| Proximity | 1 s | 5 s (last/max) | same | `light.proximity`, `light.proximity_max` |
| Accel/gyro | 20 ms | 5 s (last + derived) | same | `motion.*` |
| Events | on occurrence | on occurrence | Device RTC at detection | `event.*` |

### 8.3 Timestamp policy
1. The ingestion service publishes `{"epoch_ms": …}` to `bca182/[GROUP-ID]/time` every 30 s. The board sets its **RTC** on the first message, sets `TIME_VALID`, and re-corrects when drift exceeds 1 s. (This also exercises the RTC, `H-HW p.3`.)
2. **Influx point time:** the device `timestamp` is used if `time_valid` is true **and** it is no more than 5 s in the future and no more than 10 min in the past (which covers backlog flush). Otherwise the ingestion **receive time** is used.
3. The choice is recorded in the `ts_source` tag (`device` / `server`), and `skew_ms` = receive time − device time.

### 8.4 Ingestion service behaviour

```mermaid
flowchart TD
  R["MQTT message on bca182/GROUP-ID/#"] --> J{"JSON + schema valid?"}
  J -- "no" --> DL["dead-letter log file<br/>rx_invalid++"]
  J -- "yes" --> T["assign timestamp<br/>per 8.3"]
  T --> M["map to measurements<br/>per 8.2"]
  M --> W{"InfluxDB write OK?"}
  W -- "yes" --> OK["write_ok++"]
  W -- "no" --> BUF["bounded buffer 10k points<br/>spill to JSONL on disk"]
  BUF --> RET["retry with backoff<br/>1 s to 60 s"]
  RET --> W
```

| Concern | Behaviour |
|---|---|
| Language / libraries | Python 3.12, `paho-mqtt` 2.x, `influxdb-client`, `jsonschema` (schemas in `backend/ingest/schema/*.json`, versioned with `v`) |
| Start | `docker compose up -d` (broker, InfluxDB, Grafana, ingestion), or `python -m ingest` with a `.env` file. Both documented in the README |
| MQTT session | Persistent session (`clean_start=False`, fixed client ID), QoS 1 subscription, so the broker queues messages while ingestion is down |
| MQTT disconnect | Automatic reconnect with backoff (1–60 s). Logs every transition |
| InfluxDB down | Buffer, spill to disk, replay in order. No silent drops; `ingest_health` reports the counts |
| Duplicates | QoS 1 redelivery writes an identical point (same series + timestamp), which is idempotent |
| Time service | Publishes `/time` every 30 s |
| Simulated data | A simulator for backend testing **without the board** writes only to bucket `bca182_sim`, tagged `source=sim`. It is **never** shown on the final dashboard (`H-TS p.5`: no fabricated samples presented as live) |

### 8.5 Grafana dashboard ("ReagentGuard — [GROUP-ID]")

| # | Panel | Type | Content / units | Handout view |
|---|---|---|---|---|
| 1 | Temperature and humidity | Time series, dual axis | °C and %RH, with threshold lines at `TEMP_HIGH_C` / `RH_HIGH_PCT` | Temp & RH over time |
| 2 | Ambient light | Time series | lux, with door-open periods shaded | Light over time |
| 3 | Proximity | Time series | counts, with the `PROX_NEAR` line | Proximity over time |
| 4 | Motion | Time series | `vib_rms_g`, `peak_g` (g), `tilt_deg` (°), with `event` annotations (`SHOCK`, `TILT`) | Movement metric + events |
| 5 | Recent events | Table | time, type, value, unit | Detected events |
| 6 | Device connectivity | State timeline + Stat | online/offline from `connectivity.online` | Connectivity |
| 7 | Last data received | Stat | seconds since the last telemetry. Green < 10 s, amber < 30 s, red ≥ 30 s | Last received time |
| 8 | Commanded vs actual | State timeline (2 rows) + table of the last 10 acks | `indicator_req` vs `indicator_act`, owner | Commanded vs actual |
| 9 | Telemetry continuity | Time series | messages/min vs the expected 12/min, `seq` gaps | Supports the sustained-run evidence |
| 10 | Device health | Stat row | uptime, `dropped`, sensor ok flags, `reset_cause` | Task/sensor health |
| 11 | Active alerts | Alert list | state of the four rules below | Threshold/event alert (`H-TS p.5`) |

**Alerts (Grafana-managed rules) and threshold indicators**

Implemented in `backend/grafana/provisioning/alerting/reagentguard_alerts.yml` (as built, v0.3). Rules are evaluated
every 10 s, one alert instance per `device_id`.

| Alert | Condition | Visible as |
|---|---|---|
| `device silent` (critical) | newest `device.seq` point older than 30 s (6 missed records); also fires if there is no data for 1 h | Alert list + annotation on the Connectivity panel |
| `temperature high` | latest `temperature_c` > `TEMP_HIGH_C` (32 °C) for 10 s | Threshold line + annotation on the temperature/humidity panel + alert list |
| `humidity high` | latest `humidity_pct` > `RH_HIGH_PCT` (90 %RH) for 10 s | Same as above |
| `shock detected` | at least one `event` with type `SHOCK` in the last 1 min | Annotation on the motion panel + alert list |

No contact point is provisioned (no SMTP or webhook in the lab), so alerts are shown in Grafana only.
The 10 s `for` period (instead of the 1–5 min mean first planned) keeps the alerts demonstrable with a breath or a warm mug;
the firmware already applies hysteresis to the same thresholds.

Every panel has a readable title, units, legend, and time axis. The dashboard time picker is enabled (`H-TS p.5`). The dashboard JSON and datasource are **provisioned from the repo**, with no secrets.

---

## 9. Requirements

### 9.1 Handout section codes

| Code | Handout section | Page |
|---|---|---|
| H-OV | Overview | 1 |
| H-RQ | Requirements (resources) | 1–2 |
| H-TK | Tasks | 2 |
| H-F1 | High Level Overview / Figure 1 | 2 |
| H-HW | System Design and Hardware Inventory (incl. component table) | 2–3 |
| H-FW | STM32Cube and FreeRTOS Device Firmware | 3–4 |
| H-MQ | MQTT Communication (incl. topic table) | 4–5 |
| H-TS | Time-Series Logging and Monitoring | 4–5 |
| H-RC | Remote Monitoring and Control | 5 |
| H-VE | Verification and Evaluation (incl. test table) | 5–6 |
| H-DL | Project Deliverables | 6 |
| H-AC | Assessment Criteria | 7 |
| H-IR | Implementation Rules | 8 |

### 9.2 Functional requirements

| ID | Requirement | Trace | Verified by |
|---|---|---|---|
| FR-1 | Firmware shall be built and uploaded with PlatformIO using `framework = stm32cube` (no Arduino) and run on the RT-Spark board | H-FW p.3, H-IR p.8 | T-BLD-01/02 |
| FR-2 | Firmware shall run on FreeRTOS with the kernel sources, `ARM_CM4F` port, and a project `FreeRTOSConfig.h` | H-FW p.3 | T-BLD-03 |
| FR-3 | The repo shall include a validated custom board configuration if no exact PlatformIO board definition exists | H-FW p.3, H-IR p.8 | T-BLD-01 |
| FR-4 | The system shall read AHT10 temperature (°C) and humidity (%RH) | H-HW p.3 | T-PER-01/02 |
| FR-5 | The system shall read AP3216C ambient light and proximity | H-HW p.3 | T-PER-03/04 |
| FR-6 | The system shall read ICM20608 accel and gyro axes and derive tilt, vibration, and shock | H-HW p.3 | T-PER-05/06/07 |
| FR-7 | The system shall detect `DOOR_OPEN`, `ACCESS`, `TEMP_HIGH`, `RH_HIGH`, `SHOCK`, and `TILT` events per §2.4 | H-HW p.2–3 | T-PER-03/04/07, T-CMD-04 |
| FR-8 | Fitted buttons shall provide local input (§3.2 mapping) | H-HW p.3, H-RC p.5 | T-PER-08 |
| FR-9 | A fitted LED and the buzzer shall give local feedback and be remotely controllable | H-HW p.3, H-RC p.5 | T-PER-09/10, T-CMD-01..04 |
| FR-10 | The LCD shall show live readings and status, or its limitation shall be documented with test evidence | H-HW p.3 | T-PER-11 |
| FR-11 | The RTC, SPI Flash, microSD, IR receiver, LED matrix, and RGB LED shall each be integrated or have a tested, documented limitation | H-HW p.3 | T-PER-12..16 |
| FR-12 | The sensor task(s) shall check return status and attach `seq` and timestamp to each record | H-FW p.4 | T-PER-17, T-TEL-02 |
| FR-13 | The communication task shall connect Wi-Fi and MQTT, publish telemetry, subscribe to commands, and reconnect without blocking sensing | H-FW p.4 | T-REC-01/02 |
| FR-14 | The control task shall validate commands, drive outputs, handle buttons, and report actual state | H-FW p.4 | T-CMD-* |
| FR-15 | Tasks shall exchange data only through the FreeRTOS objects in §5.2 | H-FW p.4 | T-RTOS-04/05/06 |
| FR-16 | Env/light/proximity shall be sampled every 1–2 s, motion every 20 ms, using `vTaskDelayUntil` | H-FW p.4 | T-RTOS-02/03 |
| FR-17 | Aggregated telemetry shall be published every 5 s | H-FW p.4, H-MQ p.4 | T-TEL-01 |
| FR-18 | Serial diagnostics shall report boot, reset cause, init results, task list, faults, and network transitions | H-FW p.4 | T-BLD-03, T-RTOS-01 |
| FR-19 | Outputs shall start in a defined default state (§5.6) | H-FW p.4 | T-REC-06 |
| FR-20 | MQTT topics shall follow §7.1 with a unique group ID and device ID | H-MQ p.4 | T-TEL-01 |
| FR-21 | Telemetry, event, status, command, and ack messages shall be distinct JSON schemas (§7) | H-MQ p.5 | T-TEL-02 |
| FR-22 | The board shall publish a retained status and register an LWT | H-MQ p.4 | T-TEL-06 |
| FR-23 | At least two distinct commands (C1 indicator, C2 buzzer; C3 alarm optional) shall change onboard outputs | H-RC p.5 | T-CMD-01..04 |
| FR-24 | Invalid, unauthorized, duplicate, retained, oversize, and rate-exceeding commands shall be rejected per §7.5 and acked | H-FW p.4, H-MQ p.5, H-VE p.6 | T-CMD-05..12, 15 |
| FR-25 | Every command shall produce an ack containing the **actual** resulting state | H-MQ p.4, H-RC p.5 | T-CMD-01..04 |
| FR-26 | Requested and actual state shall be maintained separately and published | H-MQ p.5 | T-CMD-13, T-TEL-06 |
| FR-27 | A local button shall change mode/state per the documented priority rule (§7.6) | H-RC p.5 | T-CMD-13/14 |
| FR-28 | The ingestion service shall validate payloads, assign reliable timestamps, and write consistent measurements, fields, units, and tags | H-TS p.4–5 | T-TEL-03/05 |
| FR-29 | The ingestion service's start procedure and network-failure handling shall be documented | H-TS p.5 | T-REC-03/04 |
| FR-30 | Grafana shall provide the panels in §8.5, a selectable time range, and at least one threshold alert | H-TS p.5 | T-TEL-04, T-SUS-01 |
| FR-31 | A command client (MQTT client or script) shall be provided for authorized actuation | H-RC p.5 | T-CMD-01 |

### 9.3 Non-functional requirements

| ID | Requirement | Target | Trace | Verified by |
|---|---|---|---|---|
| NFR-1 | Command round-trip time (client → ack) on the LAN | median ≤ 1000 ms, max ≤ 3000 ms over ≥ 10 trials | H-VE p.6 | T-LAT |
| NFR-2 | Button → LED reaction | ≤ 50 ms, including during network activity | H-FW p.4 | T-RTOS-06/07 |
| NFR-3 | Motion period jitter | 20 ms ± 1 tick (99th percentile) over 30 min | H-FW p.4 | T-RTOS-02, T-SUS-02 |
| NFR-4 | Sensing continues during network faults | Sensor periods unchanged (± 1 tick) while offline | H-FW p.4, H-VE p.6 | T-REC-01/02 |
| NFR-5 | MQTT recovery without reflashing | Online ≤ 60 s after the network/broker returns | H-VE p.6 | T-REC-01/02 |
| NFR-6 | Telemetry completeness over 30 min | ≥ 99 % of the expected 360 records stored | H-VE p.6 | T-SUS-01 |
| NFR-7 | Resource headroom | Every task stack ≥ 20 % free. Heap min free ≥ 8 KB and stable (no leak) | H-FW p.4 | T-RTOS-08, T-SUS-03 |
| NFR-8 | Timestamp plausibility | \|`skew_ms`\| ≤ 2000 when `time_valid` | H-TS p.5, H-VE p.6 | T-TEL-03 |
| NFR-9 | No secrets in the repo | Zero matches for secret patterns. Secrets files git-ignored | H-MQ p.5, H-IR p.8 | T-SEC-01 |
| NFR-10 | Broker security | No anonymous access. ACL limits publishers per topic | H-MQ p.4 | T-CMD-12 |
| NFR-11 | Reproducibility | A third person can rebuild, flash, and run from the README alone | H-DL p.6 | T-DOC-01 |
| NFR-12 | Modularity | Drivers, tasks, protocol, and config in separate modules. Transport behind `net_if` | H-FW p.4, H-AC p.7 | Code review |
| NFR-13 | Attribution | Every external library or borrowed driver is listed with its licence | H-DL p.6 | T-DOC-01 |
| NFR-14 | Unexpected resets during the 30-min run | 0 | H-VE p.6 | T-SUS-01 |

---

## 10. Verification plan

Fill the **Observed** and **P/F** columns during testing. Every test logs evidence (screenshot/CSV/serial log) to `tests/results/`.

### 10.1 Build and platform

| ID | Requirement | Condition | Expected | Observed | P/F |
|---|---|---|---|---|---|
| T-BLD-01 | FR-1, FR-3 | `pio run` on a clean clone | SUCCESS. Flash/RAM summary printed. `framework = stm32cube` in `platformio.ini` | | |
| T-BLD-02 | FR-1 | `pio run -t upload` | Upload verified. Board reboots | | |
| T-BLD-03 | FR-2, FR-18 | Serial monitor after boot | Banner, reset cause, init results, "scheduler started", `vTaskList` shows all §5.1 tasks | | |

### 10.2 Onboard peripherals (`H-VE` "Onboard peripherals")

| ID | Requirement | Condition | Expected | Observed | P/F |
|---|---|---|---|---|---|
| T-PER-01 | FR-4 | Room baseline, 2 min | Plausible T and RH with units and timestamps, varying slightly | | |
| T-PER-02 | FR-4 | Finger or breath on the AHT10 for 30 s | T rises ≥ 1 °C, RH rises. Returns to baseline | | |
| T-PER-03 | FR-5, FR-7 | Cover the sensor / open the box / shine a flashlight, 3 cycles | lux ≈ 0 when covered, ≥ 10× rise when lit. `DOOR_OPEN` events 3/3 | | |
| T-PER-04 | FR-5, FR-7 | Palm over the sensor vs none, 5 cycles | Proximity crosses `PROX_NEAR` 5/5 | | |
| T-PER-05 | FR-6 | Board flat, still | accel z ≈ +1 g (± 0.05), x,y ≈ 0. Gyro ≈ 0 (bias recorded) | | |
| T-PER-06 | FR-6 | Rotate 90° about the silkscreen X axis | The gravity component moves to the expected axis. `tilt_deg` ≈ 90 ± 5 | | |
| T-PER-07 | FR-6, FR-7 | Tap the table/board, 5 times | 5 `SHOCK` events. Buzzer chirps if armed | | |
| T-PER-08 | FR-8 | Press each button 10× | 10 debounced events each. The documented action happens | | |
| T-PER-09 | FR-9 | LED OFF/ON/BLINK/AUTO locally | Each pattern visibly correct | | |
| T-PER-10 | FR-9 | BEEP 500 ms | Audible, auto-off. Duration ± 20 ms (log) | | |
| T-PER-11 | FR-10 | Watch the LCD for 1 min | Values update ≈ 2 Hz and match serial | | |
| T-PER-12 | FR-11 | Sync time, press reset (then power off, if a battery is fitted) | RTC keeps time across reset (and power-off) | | |
| T-PER-13 | FR-11 | Read the Flash JEDEC ID, write/read back settings, power cycle | ID matches the part. Settings persist | | |
| T-PER-14 | FR-11 | Insert microSD, mount, write CSV | File readable on a PC, **or** documented limitation | | |
| T-PER-15 | FR-11 | Press IR remote keys | Codes decoded, **or** documented limitation | | |
| T-PER-16 | FR-11 | LED matrix / RGB pattern | Visible, **or** documented limitation | | |
| T-PER-17 | FR-12 | Debug build forces an AP3216C read error | `sensor_ok.ap3216c=false`, fault bit set, other sensors and tasks continue | | |

### 10.3 FreeRTOS task behaviour

| ID | Requirement | Condition | Expected | Observed | P/F |
|---|---|---|---|---|---|
| T-RTOS-01 | FR-15, FR-18 | `vTaskList` + run-time stats | Names, priorities, and states match §5.1 | | |
| T-RTOS-02 | FR-16, NFR-3 | Log the MotionTask tick delta over 1000 cycles | 20 ms ± 1 tick | | |
| T-RTOS-03 | FR-16 | Log the SensorTask tick delta over 100 cycles | 1000 ms ± 1 tick | | |
| T-RTOS-04 | FR-15 | Broker down for 6 min (queue overflow) | `qTelemetry` fills to 60, then drop-oldest. `dropped` increments | | |
| T-RTOS-05 | FR-15 | 10 min of concurrent Sensor + Motion I2C traffic | 0 bus errors. Mutex contention count logged | | |
| T-RTOS-06 | NFR-2 | Button ISR → ControlTask (GPIO toggle or tick log) | ≤ 5 ms notification latency | | |
| T-RTOS-07 | NFR-2 | Press a button during the telemetry backlog flush | LED reacts ≤ 50 ms | | |
| T-RTOS-08 | NFR-7 | High-water marks after 30 min | Every task ≥ 20 % free | | |
| T-RTOS-09 | §5.7 | Debug build stalls DisplayTask | IWDG reset. Next status reports `reset_cause=IWDG` | | |

### 10.4 Telemetry and persistence

| ID | Requirement | Condition | Expected | Observed | P/F |
|---|---|---|---|---|---|
| T-TEL-01 | FR-17, FR-20 | Watch MQTTX for 2 min | Telemetry every 5 s ± 0.5 s on the correct topic | | |
| T-TEL-02 | FR-12, FR-21 | Validate 20 captured payloads against the schema | 20/20 valid. Units documented | | |
| T-TEL-03 | FR-28, NFR-8 | Look up a chosen `seq` in InfluxDB | Row exists. \|`skew_ms`\| ≤ 2000. `ts_source=device` | | |
| T-TEL-04 | FR-30 | Compare a Grafana value with the Influx row for the same `seq` | Same value and time | | |
| T-TEL-05 | FR-28 | Publish malformed telemetry from MQTTX | Rejected by ingestion, `rx_invalid++`, nothing written | | |
| T-TEL-06 | FR-22 | Power the board off | Retained status flips to `online:false` (LWT) within ≤ 45 s (1.5 × keepalive) | | |

### 10.5 Remote command

| ID | Requirement | Condition | Expected | Observed | P/F |
|---|---|---|---|---|---|
| T-CMD-01 | FR-23, FR-25 | C1 `mode:ON` | LED on. Ack `accepted`, `actual.indicator=ON` | | |
| T-CMD-02 | FR-23 | C1 `mode:BLINK, blink_ms:250` | LED blinks at ~2 Hz. Ack accepted | | |
| T-CMD-03 | FR-23 | C2 `BEEP 500` | Audible beep. Ack accepted | | |
| T-CMD-04 | FR-23 | C3 `armed:false`, then tap the board | Ack accepted. `SHOCK` is logged but no beep | | |
| T-CMD-05 | FR-24 | Payload `{not json` | Ack rejected `MALFORMED_JSON`. Outputs unchanged | | |
| T-CMD-06 | FR-24 | `mode:"PURPLE"` | `UNKNOWN_VALUE` | | |
| T-CMD-07 | FR-24 | `duration_ms: 99999` | `OUT_OF_RANGE` | | |
| T-CMD-08 | FR-24 | Wrong `device_id` | `WRONG_DEVICE` | | |
| T-CMD-09 | FR-24 | Resend the same `cmd_id` | `DUPLICATE_ID`, no re-execution | | |
| T-CMD-10 | FR-24 | 400-byte payload | `PAYLOAD_TOO_LARGE` | | |
| T-CMD-11 | FR-24 | Command published with retain=1 | `RETAINED`, not actuated | | |
| T-CMD-12 | FR-24, NFR-10 | Client without credentials, or the board account publishing `cmd/` | Broker refuses (connect or ACL) | | |
| T-CMD-13 | FR-26, FR-27 | Press LEFT, then remote `ON` within 60 s. Then remote `OFF` | `ON` → `LOCAL_OVERRIDE`. `OFF` → accepted | | |
| T-CMD-14 | FR-27 | Wait 60 s after the last press, then remote `ON` | Accepted. Owner back to REMOTE | | |
| T-CMD-15 | FR-24 | 10 commands within 1 s | Excess → `RATE_LIMITED`. Device stays stable | | |

### 10.6 Command latency (≥ 10 trials; `H-VE p.6`)

Trials alternate C1/C2/C3. Evidence: `tests/results/latency.csv` from `tools/cmd_client.py`.

| Trial | cmd_id | Command | t0 (pub) | t1 (ack) | RTT (ms) | `apply_ms` | Output observed? |
|---|---|---|---|---|---|---|---|
| L-01 | | | | | | | |
| L-02 | | | | | | | |
| L-03 | | | | | | | |
| L-04 | | | | | | | |
| L-05 | | | | | | | |
| L-06 | | | | | | | |
| L-07 | | | | | | | |
| L-08 | | | | | | | |
| L-09 | | | | | | | |
| L-10 | | | | | | | |
| L-11 | | | | | | | |
| L-12 | | | | | | | |
| **Summary** | | | | | **min / median / max** = ___ / ___ / ___ | | Pass if NFR-1 is met |

### 10.7 Failure and recovery (`H-VE` "Failure and recovery")

| ID | Requirement | Condition | Expected | Observed | P/F |
|---|---|---|---|---|---|
| T-REC-01 | FR-13, NFR-4/5 | `docker stop mosquitto` for 60 s, then start | Serial shows Sensor/Motion periods unchanged. Button → LED still works. Records buffered. Reconnect ≤ 35 s after restart. Backlog flushed with original `seq`. **No reflash** | | |
| T-REC-02 | FR-13, NFR-4/5 | Turn the Wi-Fi AP off for 120 s, then on | LWT `offline` visible in Grafana. Rejoin + online ≤ 60 s after the AP returns. Sensing continues | | |
| T-REC-03 | FR-29 | Stop ingestion for 60 s, then start | Broker queues QoS 1 messages. No `seq` gap in Influx after the restart | | |
| T-REC-04 | FR-29 | Stop InfluxDB for 60 s, then start | Ingestion buffers and replays. No gap. `write_fail` then `write_ok` counts logged | | |
| T-REC-05 | FR-19 | Power-cycle the board | Outputs OFF → AUTO. Status `online`, `reset_cause=POR`. New `boot_id` | | |

### 10.8 Sustained run (`H-VE` "Sustained run")

| ID | Requirement | Condition | Expected | Observed | P/F |
|---|---|---|---|---|---|
| T-SUS-01 | NFR-6, NFR-14, FR-30 | Run ≥ 30 min continuously with the dashboard open. Do controlled stimuli during the run (one per sensor) | Expected records = run seconds ÷ 5 (360 for 30 min). Received ≥ 99 %. Report: missing `seq`, disconnections (count + duration), resets (0), sensor error counters | | |
| T-SUS-02 | NFR-3 | Motion jitter statistics over the same run | Max lateness ≤ 1 tick (99th percentile) | | |
| T-SUS-03 | NFR-7 | Heap min-free at t = 0 / 15 / 30 min | Stable (no downward trend) | | |

`tools/continuity_report.py` queries InfluxDB for the run window and prints expected vs received, gap list, and disconnection intervals. Its output is saved to `tests/results/sustained_run.md`.

### 10.9 Security and documentation

| ID | Requirement | Condition | Expected | Observed | P/F |
|---|---|---|---|---|---|
| T-SEC-01 | NFR-9 | Search the full git history for SSID/password/token patterns | 0 hits. `secrets.h`, `.env`, `secrets.ini` are git-ignored | | |
| T-DOC-01 | NFR-11, NFR-13 | A classmate follows the README on a clean machine | Builds, flashes, sees telemetry, sends a command. No undocumented steps | | |

---

## 11. Deliverables checklist

### 11.1 Repository contents (`H-DL p.6`, `H-IR p.8`)

```
bca182-project2-[GROUP-ID]/
├── README.md                 # rebuild / flash / run / test, pin map, dependencies + licences, limitations
├── .gitignore                # .pio/, build output, secrets.h, secrets.ini, .env, *.log
├── firmware/
│   ├── platformio.ini        # platform=ststm32, framework=stm32cube, board=black_f407zg (STM32F407ZGT6, 1 MB/128 KB), upload_protocol=stlink
│   ├── boards/               # custom board JSON (if no exact PlatformIO board)
│   ├── cubemx/               # .ioc (reference only; PlatformIO builds the project)
│   ├── include/              # FreeRTOSConfig.h, app_config.h, secrets.example.h
│   ├── lib/                  # FreeRTOS-Kernel, coreMQTT, coreJSON, sensor drivers
│   └── src/                  # main.c, tasks/, drivers/, app/, net/
├── backend/
│   ├── docker-compose.yml    # mosquitto, influxdb, grafana, ingest
│   ├── .env.example          # placeholders only
│   ├── mosquitto/            # mosquitto.conf, acl.example, passwd.example
│   ├── ingest/               # service, schema/*.json, requirements.txt
│   └── grafana/              # provisioning/ (datasource, dashboard JSON)
├── tools/                    # cmd_client.py, continuity_report.py, simulator.py (sim bucket only)
├── tests/                    # test_matrix.md, results/ (CSV, logs, screenshots)
└── docs/                     # PRD.md, report/, images/
```

### 11.2 Laboratory report sections (`H-DL p.6`)

1. Application problem and chosen scenario (§2)
2. Complete system architecture (§4)
3. Board and component inventory, with pin map and limitations (§3)
4. FreeRTOS task design and synchronization (§5)
5. MQTT topics and payloads (§7)
6. InfluxDB schema and signal traceability (§8.2)
7. Grafana panels and alerts (§8.5)
8. Local and remote control logic, including the priority rule (§7.6)
9. Verification matrix with results, latency stats, recovery and sustained-run results (§10)
10. Limitations, justified exclusions, and acknowledgements (external code and libraries)

### 11.3 Photos (actual board)

| # | Photo |
|---|---|
| P-01 | Whole board, top, with modules labelled (annotated) |
| P-02 | Whole board, back (silkscreen) |
| P-03 | Close-ups: AHT10, AP3216C, ICM20608 (with part markings legible) |
| P-04 | Close-ups: RW007 label, LCD, buzzer, buttons, user LED(s), microSD, SPI Flash, RTC battery holder, IR receiver |
| P-05 | Board in the "cabinet" setup (box/drawer) with the LCD showing live data |
| P-06 | LED before / after a remote `ON` command (pair) |
| P-07 | LED in BLINK (short video or burst) |
| P-08 | Buzzer test (short video with audio) |
| P-09 | Light test: covered vs uncovered |
| P-10 | Proximity test: hand near |
| P-11 | Motion test: tilt and tap |
| P-12 | Temperature test: finger or breath on the AHT10 |
| P-13 | Local override: button pressed and LED changing |

### 11.4 Screenshots

| # | Screenshot |
|---|---|
| S-01 | `pio run` success with memory usage |
| S-02 | `pio run -t upload` success |
| S-03 | Serial boot log: reset cause, init results, I2C scan, scheduler start |
| S-04 | `vTaskList` / run-time stats output |
| S-05 | Stack high-water marks + heap minimum |
| S-06 | MQTTX: telemetry stream |
| S-07 | MQTTX: retained status `online` and LWT `offline` |
| S-08 | MQTTX: valid command + `accepted` ack showing actual state |
| S-09 | MQTTX: malformed command + `rejected` ack |
| S-10 | MQTTX: `LOCAL_OVERRIDE` rejection |
| S-11 | InfluxDB Data Explorer: raw records with timestamps |
| S-12 | Grafana: full dashboard |
| S-13 | Grafana: each sensor panel showing the controlled change |
| S-14 | Grafana: alert firing (TempHigh or DeviceSilent) |
| S-15 | Grafana: commanded vs actual panel |
| S-16 | Recovery: serial log disconnect → reconnect + Grafana gap/backfill |
| S-17 | Latency CSV + min/median/max |
| S-18 | 30-min run continuity report |
| S-19 | GitHub commit history |
| S-20 | Repo tree showing `secrets.example.h` and `.gitignore` (no secrets) |

---

## 12. Rubric mapping (100 points, `H-AC p.7`)

| Criterion | Pts | Earned through PRD sections | Key evidence |
|---|---|---|---|
| System concept and architecture | 10 | §2 scenario, §3 inventory, §4 architecture, §9 traceable requirements | Report §1–3, architecture diagram, inventory table |
| Onboard peripheral integration | 20 | §3, §5.4, §5.7, §10.2, milestones M3–M7 | T-PER-*, P-03…P-12, documented limitations |
| STM32Cube/FreeRTOS firmware design | 20 | §1.3, §5 (tasks, priorities, sync, errors), §6 transport abstraction, M1–M2 | T-BLD-*, T-RTOS-*, S-01…S-05 |
| MQTT and remote control | 15 | §7 (topics, schemas, validation, ack, requested vs actual, priority) | T-CMD-*, T-TEL-06, S-06…S-10 |
| InfluxDB and Grafana | 15 | §8 (schema, timestamps, ingestion, panels, alerts) | T-TEL-03/04/05, S-11…S-15 |
| Testing and reliability | 10 | §10 (matrix, latency, recovery, 30-min run) | T-LAT, T-REC-*, T-SUS-*, S-16…S-18 |
| Documentation and repository | 10 | §11 repo + report, NFR-9/11/13 | T-SEC-01, T-DOC-01, S-19, S-20 |
| **Gate** | — | §1.2 completeness gate | All three capabilities demonstrated live |

---

## 13. Milestones

Legend: 🔌 = needs the physical board, 💻 = PC only.

| # | Milestone | Exit criterion | Needs | Depends on |
|---|---|---|---|---|
| M0 | Setup: VS Code + PlatformIO, repo skeleton, `.gitignore`, secrets template. **Obtain the V1.1 schematic** and fill the §3.5 worksheet | Schematic in `docs/` ✔ (2026-12-14). Worksheet "Documented" column filled ✔. Board manifest chosen: `black_f407zg` ✔. Remaining: repo skeleton, `.gitignore`, secrets template | 💻 (+🔌 for continuity checks) | — |
| M1 | **Minimal PlatformIO + STM32Cube + FreeRTOS blink:** two tasks blink an LED at different rates, HSI → PLL clock, HAL timebase on TIM6 | Builds and uploads via PlatformIO. Both rates visible. Scheduler running | 🔌 | M0 (needs the LED pin) |
| M2 | Diagnostics: UART logging with `mtxLog`, reset cause, `vTaskList`, stack/malloc hooks, IWDG + `egAlive` | S-03/S-04-style output | 🔌 | M1 |
| M3 | Buttons (EXTI → notification), LED patterns, buzzer. ControlTask skeleton with default state | T-PER-08/09/10 pass | 🔌 | M2 |
| M4 | I2C bring-up + **bus scan** (records real addresses), `mtxI2C`, **AHT10** driver in SensorTask | T-PER-01/02 pass | 🔌 | M2 |
| M5 | **AP3216C** driver. Calibrate `DOOR_OPEN_LUX` and `PROX_NEAR` | T-PER-03/04 pass | 🔌 | M4 |
| M6 | **ICM20608** driver, MotionTask 50 Hz, tilt/vibration/shock | T-PER-05/06/07, T-RTOS-02 pass | 🔌 | M4 |
| M7 | Remaining modules: LCD + DisplayTask, RTC, SPI Flash, microSD, IR, LED matrix/RGB → integrate or document the limitation | T-PER-11…16 done | 🔌 | M3–M6 |
| W0 | **Wi-Fi feasibility spike** (run in parallel from M2): identify the interface, choose a path (§6.4), get a raw TCP connection to the broker | TCP connect, or fallback request sent | 🔌 | M2 |
| M8 | `net_if` + coreMQTT: connect, publish, subscribe, LWT, reconnect state machine | Messages seen in MQTTX | 🔌 | W0, M7 |
| B1 | Backend: Docker Compose with Mosquitto (auth + ACL), InfluxDB, Grafana. Provisioning in the repo | Services up from a clean clone | 💻 | M0 |
| B2 | Ingestion service + schemas + time publisher + simulator (**sim bucket only**) | Simulated records in `bca182_sim` | 💻 | B1 |
| B3 | Grafana dashboard + alert rules (built against sim, then pointed at real data) | All §8.5 panels exist | 💻 | B2 |
| M9 | End-to-end real telemetry: board → broker → Influx → Grafana | T-TEL-01…06 pass | 🔌 | M8, B3 |
| M10 | Remote control: C1–C3, validation pipeline, acks, priority rule, `cmd_client.py` | T-CMD-* pass | 🔌 | M9 |
| M11 | Robustness: backlog flush, time sync to RTC, fault injection, rate limits | T-PER-17, T-RTOS-04/09 pass | 🔌 | M10 |
| M12 | Verification runs: latency ×12, recovery tests, 30-min sustained run | §10.6–10.8 filled | 🔌 | M11 |
| M13 | Documentation: README, report, photos, screenshots, final history clean-up | T-SEC-01, T-DOC-01 pass. §11 checklist complete | 🔌 (photos) + 💻 | M12 |

```mermaid
flowchart LR
  M0["M0 Setup + schematic"] --> M1["M1 PIO + FreeRTOS blink"]
  M1 --> M2["M2 Diagnostics"]
  M2 --> M3["M3 Buttons, LED, buzzer"]
  M2 --> M4["M4 I2C + AHT10"]
  M4 --> M5["M5 AP3216C"]
  M4 --> M6["M6 ICM20608"]
  M3 --> M7["M7 LCD, RTC, Flash, SD, IR"]
  M5 --> M7
  M6 --> M7
  M2 -.-> W0["W0 Wi-Fi spike"]
  W0 --> M8["M8 net_if + MQTT"]
  M7 --> M8
  M0 --> B1["B1 Docker backend"]
  B1 --> B2["B2 Ingestion + sim"]
  B2 --> B3["B3 Grafana + alerts"]
  M8 --> M9["M9 End-to-end telemetry"]
  B3 --> M9
  M9 --> M10["M10 Remote control"]
  M10 --> M11["M11 Robustness"]
  M11 --> M12["M12 Verification runs"]
  M12 --> M13["M13 Docs + report"]

  classDef board fill:#fde2c8,stroke:#c0602a,color:#000
  classDef pc fill:#d6e8fb,stroke:#2a6bc0,color:#000
  class M1,M2,M3,M4,M5,M6,M7,W0,M8,M9,M10,M11,M12 board
  class M0,B1,B2,B3,M13 pc
```

---

## 14. Risks, assumptions, and open questions

### 14.1 Risks

| ID | Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|---|
| R-1 | **No STM32Cube/FreeRTOS driver exists for the RW007 Wi-Fi module.** It is wired to SPI2 as a raw-frame NIC (§6.1), so the vendor's RT-Thread driver must be ported **and** lwIP must run on the host. AT-over-UART is not reachable on this wiring | High | Critical (no MQTT means no logging or control) | Early W0 spike with the three-step exit test in §6.4. `net_if` abstraction. Ask the instructor about Paths 3/4 early (OQ-16) |
| R-2 | ~~No schematic in the provided material~~ **Resolved in v0.2:** HW1.1 schematic obtained (SCH). Residual risk: the unit on the bench differs from the drawing | Low | Medium | Run each on-board check in §3.5 before writing a driver on top of it |
| R-3 | **PlatformIO + stm32cube + FreeRTOS integration.** No guaranteed exact board manifest. FreeRTOS not supplied automatically. SysTick/HAL timebase conflict. Hard-float ABI for `ARM_CM4F`. (HSE is now known: 8 MHz) | Medium | High | M1 first. Start on HSI → PLL, then switch to HSE once the blink works. TIM6 timebase. Custom board JSON if needed. Commit a known-good minimal project |
| R-4 | LCD driver effort. Now bounded: ST7787/ST7789-class, 8-bit FSMC, 240 × 240 (SCH-8) | Low | Medium | Time-box to 2 days. Otherwise document the limitation with test evidence |
| R-5 | Sensor drivers written for RT-Thread are not usable as-is | High | Medium | Write small HAL drivers from datasheets. Acknowledge any borrowed logic |
| R-6 | Shared-bus contention (I2C/SPI) causes errors or jitter | Medium | Medium | Mutex with priority inheritance, short transactions, bus-recovery routine, T-RTOS-05 |
| R-7 | Campus network blocks the device (captive portal, enterprise auth, client isolation) | High | High | Private WPA2-PSK hotspot or router for development and demo (OQ-11) |
| R-8 | Memory leak or stack overflow appears only in the 30-min run | Medium | High | Static allocation where possible, `heap_4` minimum tracking, hooks, early 30-min dry runs from M9 |
| R-9 | Time not synced, so timestamps look implausible | Medium | Medium | `/time` topic → RTC. Server-time fallback with `ts_source` tag |
| R-10 | Secrets leak into git history | Low | High | Templates + `.gitignore` from M0. Pre-commit secret search (T-SEC-01) |
| R-11 | Missing accessories (RTC coin cell, microSD card, IR remote) | Medium | Low | Document as limitations with test evidence. Request accessories early |
| R-12 | Simulated data mistaken for live data | Low | High (academic integrity) | Separate `bca182_sim` bucket + `source=sim` tag. Sim never on the final dashboard |
| R-13 | **Shared buses.** SPI2 carries the RW007 and the Flash. I2C2 carries the AP3216C, the ICM-20608, and the audio codec | Certain | Medium | `mtxSPI2` and `mtxI2C2` (§5.2). Keep the codec in reset/idle. T-RTOS-05 bus-contention test |

### 14.2 Assumptions

| ID | Assumption |
|---|---|
| A-1 | One RT-Spark V1.1 board per group, matching the photos in `img/` |
| A-2 | A WPA2-PSK network (hotspot/router) is available for development and the demo |
| A-3 | The backend runs on a team laptop with Docker. The broker is not internet-exposed |
| A-4 | The handout's suggested topic structure (with `device_id` in the payload) is acceptable as `bca182/[GROUP-ID]/…` |
| A-5 | InfluxDB 2.7 OSS + Grafana (current OSS) are acceptable versions |
| A-6 | FreeRTOS LTS libraries (coreMQTT, coreJSON) are acceptable "middleware", with acknowledgement |
| A-7 | Scenario A is chosen (pending confirmation) |

### 14.3 Open questions

**Answered in v0.2 from the board documentation** (each still gets its on-board check in §3.5):

| ID | Question | Answer | Source |
|---|---|---|---|
| OQ-1 | Where is the schematic? | `docs/RT-Spark_schematic_HW1.1.pdf` (official, Rev HW1.1) | SCH title blocks |
| OQ-2 | AHT10: bus, pins, address | Fitted part is **AHT21**. Software I2C on SCL PE0 / SDA PE1, address 0x38 | SCH-5, SCH-6 |
| OQ-3 | AP3216C: bus, pins, address, INT | I2C2 (SCL PF1 / SDA PF0), address 0x1E, INT PG13 | SCH-5, SCH-6 |
| OQ-4 | ICM20608: bus, pins, address, INT | ICM-20608-G on I2C2 (CS tied high), address 0x68 (AD0 = GND), INT PG12 | SCH-5, SCH-6 |
| OQ-5 | Debug probe and virtual COM port | Onboard ST-LINK/V2-1 (STM32F103CBT6), `upload_protocol = stlink`. VCP on USART1: TX PA9, RX PA10 | SCH-1, SCH-12 |
| OQ-6 | HSE and LSE crystals | HSE 8 MHz, LSE 32.768 kHz, both fitted | SCH-5; BSP `.ioc` |
| OQ-7 | User LEDs, RGB | Two controllable LEDs, both active-low: red PF12, blue PF11. No discrete RGB LED; the LED matrix provides colour | SCH-5, SCH-6 |
| OQ-8 | Buzzer type and pin | Active buzzer on PB0, active-high (NPN low-side) | SCH-6 |
| OQ-9 | Buttons | UP PC5, DOWN PC1, LEFT PC0, RIGHT PC4. Active-low, pull-up | SCH-5; SDK |
| OQ-10 | RW007 host interface | SPI2 (PB13/PC2/PC3), CS PF10, INT PG11, RST PG15. NIC mode, so the host needs lwIP. AT-over-UART is not reachable on this wiring. *Firmware version: read at runtime during W0* | SCH-10, SCH-5; `rw007` package |
| OQ-12 | LCD, LED matrix, "5V DAT GND" | LCD: ST7787/ST7789-class, 240 × 240, 8-bit FSMC (NE3), BL PF9. Matrix: 19 × SK6805 on PA7 + EN PF2. "5V DAT GND": probably `LED_EXT_IO` = PC6 (*confirm by continuity*) | SCH-5, SCH-6, SCH-8 |
| OQ-13 | Coin cell, Flash, microSD | CR1220 holder, **empty** in IMG-1. Flash = W25Q128 on SPI2, CS PB12. microSD = 4-bit SDIO, card-detect PF3. *Whether you have a microSD card is still your call* | SCH-2, SCH-5, SCH-7; IMG-1 |

**Still open (only you or the instructor can answer):**

| ID | Question | Why it blocks |
|---|---|---|
| **OQ-18** | **CHOSEN SCENARIO** (A recommended, §2.3) | Thresholds, event names, dashboard |
| OQ-15 | Group ID and device ID to use in topics | M8, `[GROUP-ID]` placeholders |
| OQ-17 | Submission and demo deadline, team size, and roles | Milestone dates. Whether Path 1's 2–3 weeks fits |
| OQ-16 | Will the instructor accept fallback Path 3 (external UART Wi-Fi on PMOD2) or Path 4 (serial bridge) if the RW007 port is not done in time? `H-HW p.3` says "Use onboard Wi-Fi for MQTT" | Contingency. **Ask now**, not after the spike fails |
| OQ-11 | What Wi-Fi network will be used for the demo (WPA2-PSK hotspot allowed)? | W0/M8 |
| OQ-14 | Is an IR remote available? Is a microSD card available? Can you get a CR1220 cell? | M7 (T-PER-15), R-11 |
| OQ-19 | Docker is **not installed** on the development PC (checked 2026-12-14). Install Docker Desktop, or run the backend on a teammate's machine? | B1 |

---

## Appendix A — Silkscreen pin labels (read from IMG-2, back side)

### A.1 40-pin expansion header (2 × 20)
Pin numbering is **inferred**: pin 1 is at the "▲" marker at the left end of the header on the front (IMG-1, IMG-3), which is the right end on the back. Odd pins are on the inner row. The power and ground positions match the common 40-pin single-board-computer layout. Confirm with a meter before use.

| Pin | Label | Pin | Label |
|---|---|---|---|
| 1 | 3.3V | 2 | 5V |
| 3 | PB7 | 4 | 5V |
| 5 | PB6 | 6 | GND |
| 7 | PA8 | 8 | PA2 |
| 9 | GND | 10 | PA3 |
| 11 | PA1 | 12 | PA0 |
| 13 | PB14 | 14 | GND |
| 15 | PB15 | 16 | PG0 |
| 17 | 3.3V | 18 | PB2 |
| 19 | PG1 | 20 | GND |
| 21 | PG3 | 22 | PG2 |
| 23 | PG5 | 24 | PG4 |
| 25 | GND | 26 | PG6 |
| 27 | PD7 | 28 | PG7 |
| 29 | PF15 | 30 | GND symbol with "x" mark (meaning TO VERIFY) |
| 31 | PD10 | 32 | PD9 |
| 33 | PD8 | 34 | GND symbol with "x" mark (meaning TO VERIFY) |
| 35 | PE14 | 36 | PE15 |
| 37 | PE12 | 38 | PE13 |
| 39 | GND | 40 | PE11 |

### A.2 PMOD connectors (2 × 6, square pad = pin 1 on the back)

| Row position (from square pad) | Upper group → **PMOD2** ("Type 1A/3A") | Lower group → **PMOD1** |
|---|---|---|
| Signal row 1 (pin 1) | PD11 | PA4 |
| Signal row 2 | PB10 | PA7 |
| Signal row 3 | PB11 | PA6 |
| Signal row 4 | PD12 | PA5 |
| GND | GND | GND |
| VCC | 3.3V | 3.3V |
| Second column (same rows) | PF7, PF6, PF5, PF4, GND, 3.3V | PE2, PE5, PE3, PE4, GND, 3.3V |

The group-to-connector assignment was a positional inference in v0.1. SCH-5 confirms it: PMOD1 is SPI-type (SPI1 on PA4–PA7, plus PE2–PE5) and PMOD2 is UART-type (USART3: TXD PB10, RXD PB11, CTS PD11, RTS PD12, plus PF4–PF7). See §3.4.

### A.3 Other back-side markings
"5V DAT GND" 3-pin header, BOOT0 test pad, solder pads J1/J2/J3/J4, two 5V/GND and two 3.3V/GND 3-pin rows, and "HW: V1.1 24/23 www.rt-thread.org".
