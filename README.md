# Overheat Node

An **ESP32-S3**-based indoor heat-stress monitoring and **early-warning** device. Rather than only alerting when "it is already hot," it uses the warming trend over the past 10 minutes to predict how many minutes remain until a threshold is crossed, issuing an alert before the limit is reached. It also computes heat-stress indices such as WBGT, Heat Index, and Dew Point, and classifies thermal comfort (muggy / dry / humid, etc.) based on dew point.

Included features: 3-page 0.96″ OLED local display, onboard Wi-Fi AP web dashboard, continuous LittleFS CSV logging, and buzzer + dual-color LED alerts.

> This README is written for **replicators**. The goal: grab the archive, follow the steps, get it running within two hours, and understand what each step verifies.
> Experimental data and conclusions are in [`docs/report/`](docs/report/README.md); development logs and troubleshooting notes are in [`docs/STATUS.md`](docs/STATUS.md).

---

## 1. Capabilities

| Capability | Implementation | Notes |
|---|---|---|
| Air Temp & Humidity | AHT20 (`0x38`) | State machine, predictor, and alarms **use this channel only** |
| Illuminance | BH1750 (`0x23`) | Display/annotation only; does not trigger alarms |
| Barometric Pressure | BMP280 (`0x77`, co-located on AHT20 board) | Display/annotation only |
| Contact / Liquid Temp | DS18B20 (`G6`, 10 kΩ pull-up) | **Display only**; excluded from alarms and prediction |
| Heat-Stress Indices | WBGT (ISO 7243 non-radiative), Heat Index (Rothfusz), Dew Point (Magnus) | See `src/metrics.h` |
| Thermal Comfort | Dew-point primary criterion (ASHRAE 55) | See `src/comfort.h`, OLED Page 2 |
| Early Prediction | 10 min sliding-window OLS slope → time-to-threshold ETA | See `src/predictor.h`, ~10 min lead time (23 °C lower bound to prevent false alarms) |
| Mobile Push Alerts | Dedicated FreeRTOS task on Core 0 (PushPlus / Webhook) | See `src/notify.h`; supports 5 tiered channels (WeChat / App / Email / SMS / Voice), zero blocking |
| Local Alarms | Active buzzer (tiered cadence) + Red/Green LEDs | Fully non-blocking |
| Local Display | 3-page OLED carousel + push-button switch | `AHT20 AIR` / `HEAT STRESS` / `COMFORT` (short press toggles `DS18B20 PROBE` view) |
| Web Dashboard | Onboard AP `OverheatNode` → http://192.168.4.1 | Real-time charts, threshold lines, sensor health |
| Data Logging | LittleFS, one CSV row every 5 s, rotated by boot index | Web download / script export |
| Simulation Mode | Synthetic temperature curve (5 min or 60 min period) | Verify the state machine without hardware (`SIM` tag shown on OLED/web/CSV) |

**State Machine Thresholds** (0.5 °C hysteresis to prevent chatter near thresholds):

| State | Enter | Exit | Behavior |
|---|---|---|---|
| NORMAL | < 27.0 °C | — | Green LED solid ON, no alarm |
| WARNING | ≥ 27.0 °C | < 26.5 °C | Both LEDs slow-blink in phase, buzzer short beep every 5 s |
| ALARM | ≥ 29.5 °C | < 29.0 °C | Red LED fast-blink at 5 Hz, buzzer long beep every 0.5 s |

---

## 2. Bill of Materials (Final In-Board Active Modules: 74.93 CNY)

> Prices below reflect actual paid receipts for the finalized working modules on the board. Three mid-project casualties—an un-soldered BH1750 (8.61 CNY, refunded), an intermittent SHT40 (15.84 CNY, refunded), and a 0.5 m bare-lead DS18B20 probe #1 (6.39 CNY, failed after 77.5 °C hot-water testing, not refunded)—are excluded from the final hardware cost.

| Component | Model | Qty | Paid (CNY) | Notes |
|---|---|---|---|---|
| MCU | ESP32-S3-DevKitC-1 **N16R8** (pre-soldered) | 1 | 38.62 | 16 MB flash + 8 MB PSRAM; onboard **CH340** UART0 |
| Display | 0.96″ OLED 128×64 I2C (white) | 1 | 10.55 | 4-pin `GND VCC SCL SDA`, **SSD1306 (`0x3C`)** |
| Temp & Humidity | AHT20 + onboard BMP280 (bent headers) | 1 | 8.60 | I2C `0x38` / `0x77`; replaced refunded SHT40 |
| Illuminance | GY-302 BH1750 (pre-soldered) | 1 | 6.59 | I2C `0x23`; replaced refunded un-soldered unit |
| Temp Probe | DS18B20 waterproof 1 m + terminal adapter | 1 | 6.00 | Contact/liquid channel only; replaced failed probe #1 |
| Buzzer | Active buzzer module | 1 | 3.39 | Active-HIGH trigger on `G7` |
| Button | 6×6×6 mm tactile push-button (5-pack) | 1 pk | 1.18 | One leg to `G17`, other to `GND`, internal pull-up |
| **Active Subtotal** | **7 In-Board Modules** | **—** | **74.93** | **Excludes refunded/failed units; ~15 CNY lab passives** |
| Lab Passives | 830-pt breadboard, jumpers, Red/Green LEDs, 110 Ω ×2, 10 kΩ ×1, USB-C | 1 set | ~15.00 | Reusable lab consumables; **110 Ω LED resistors mandatory** |

---

## 3. Wiring

For full pin-by-pin instructions, breadboard layout diagrams, and step-by-step checkpoints, see **[`docs/hardware/wiring.md`](docs/hardware/wiring.md)** (along with [`breadboard-continuity.md`](docs/hardware/breadboard-continuity.md) to test breadboard continuity using an LED).

Quick Reference:

| Function | GPIO | Notes |
|---|---|---|
| I2C SDA | **G4** | OLED / AHT20 / BMP280 / BH1750 wired in parallel |
| I2C SCL | **G5** | Same as above |
| DS18B20 DQ | **G6** | **10 kΩ pull-up from G6 to 3V3**, Red → 3V3, Black → GND |
| Buzzer | **G7** | Active-HIGH trigger |
| Red LED | **G15** | 110 Ω in series; omitting the resistor will cause overcurrent |
| Green LED | **G16** | 110 Ω in series |
| Button | **G17** | Other side to GND |

**Do NOT use**: G19/G20 (USB), G0/G45/G46 (strapping pins; pulling low prevents normal boot), G33–G37 (reserved for octal PSRAM on N16R8).

> Note: `docs/hardware/wiring.md` documents physical pitfalls such as female jumper headers failing to make contact in breadboard holes—read it first to save hours of debugging.

---

## 4. Software Environment

- VS Code + **PlatformIO extension** (tested with PlatformIO Core **6.2.0**)
- Framework: `espressif32` (Arduino, ESP-IDF **v5.5.5**)
- Dependencies **do not need manual installation**; `lib_deps` in `platformio.ini` will fetch them automatically on first build:
  `Adafruit AHTX0`, `Adafruit SHT4x Library`, `claws/BH1750` (1.3.0), `paulstoffregen/OneWire` (2.3.8), `olikraus/U8g2`
  BMP280 uses a custom driver (`src/bmp280.h`) with no third-party library dependency.

---

## 5. Build & Flash

```bash
# 1) Build
pio run

# 2) Flash (adjust COM port to match USB-SERIAL CH340 in Device Manager)
pio run -t upload --upload-port COM7

# 3) Open serial monitor
pio device monitor -b 115200
```

### Three Critical Pitfalls

1. **Flash must be configured as 16 MB**. The default `esp32-s3-devkitc-1` board definition assumes N8 (8 MB). Changing only `board_build.flash_size` is insufficient—the bootloader header reads `board_upload.flash_size`. Both are already set to 16 MB in `platformio.ini`; otherwise you will hit the classic boot loop:
   `partition 3 invalid - offset 0x650000 size 0x640000 exceeds flash chip size 0x800000`
   To check your board's flash size: `pio pkg exec -- esptool.py --port COM7 flash_id` and inspect `Detected flash size`.
2. **Do not enable USB-CDC**. This board routes USB through a CH340 bridge on UART0. Enabling `ARDUINO_USB_CDC_ON_BOOT` redirects `Serial` to the unconnected native USB port, leaving the serial monitor blank. It is disabled in this project.
3. **Close the serial monitor before flashing**, otherwise upload fails with `could not open port ... busy`.

If the OLED stays blank or shows garbled pixels (a few vendors ship SH1106 controllers instead of SSD1306):

```bash
pio run -e esp32-s3-devkitc-1-sh1106 -t upload --upload-port COM7
```

---

## 6. Power-On Self-Test (Expected Output)

When wired correctly, the serial monitor should output something like this (exact values will vary; **4/4 devices passing** is the key):

```
==============================================
 Overheat Node  boot=7
 build=Oct 26 2026 18:20:11  reset=POWERON
==============================================
[i2c] scan 0x08..0x77 (SDA=G4 SCL=G5)
[i2c] 0x23 found
[i2c] 0x38 found
[i2c] 0x3C found
[i2c] 0x77 found
[ OK ] AHT20 SN=24.02C prod=0x43979BF8F5A1 rev=0x12
[ OK ] BH1750 addr=0x23
[ OK ] BMP280/BME280 barometer 0x77
[ OK ] DS18B20 count=1 first_ROM=284F3DDC pin=G6
[ OK ] OLED 128x64 (SSD1306)
[ OK ] LittleFS log -> /log/b0007.csv (free 3456 KB)
[ OK ] Self-test passed: 4 / 4 devices
[wifi] AP "OverheatNode" pass overheat123 -> http://192.168.4.1
```

If any device reports `[FAIL]`, the firmware prints targeted troubleshooting hints (e.g., for DS18B20: whether the 10 kΩ pull-up to 3V3 is installed) and **never substitutes fake data**—missing readings display as `n/a` / `- -`.

---

## 7. Usage

### OLED Display (3-Page 4 s Auto-Rotation + Contact Probe Toggle)

1. **AHT20 AIR**: Large air temperature (°C), trend arrow, state (`NORMAL`/`WARNING`/`ALARM`), threshold progress bar + `LIM 27.0` (switches to `ETA x.xm` during early warning), and four status squares in the top-right corner indicating sensor health.
2. **HEAT STRESS**: WBGT / HI / Dew Point + bottom row `T/RH/LUX`.
3. **COMFORT**: Large comfort label (e.g., `MUGGY` / `DRY` / `HUMID`) + dew point / barometric pressure + bottom row `T/RH/LUX`.
4. **DS18B20 PROBE** (dedicated contact view via button short press; press again to resume 3-page air carousel): Waterproof probe temperature and status.

Button: Short press toggles between the 3-page air carousel and the contact probe view; long press (3 s) toggles mute. `SIM` on the right side of the header indicates simulated data is active.

### Web Dashboard

Connect a phone to Wi-Fi `OverheatNode` (password `overheat123`) → open **http://192.168.4.1** in a browser (if the board is also connected to a router/hotspot, the top card automatically displays a clickable **LAN IP** so you don't need to check the serial monitor).
The dashboard includes: status badge, 4-channel sensor health, cloud & push notification counters, WBGT/HI/dew point/illuminance/warming rate/ETA, 10-minute trend chart (yellow dashed line = OLS linear fit), threshold dashed lines, buzzer mute toggle, a one-click "Test Mobile Push" button, and a collapsible **"Field Demo Debug (Offline Ready)"** bar at the bottom (toggle simulated warming `/demo/sim`, fault injection `/demo/fail`, and full-channel alarm test `/notify/test?alarm=1`).
On page load, the browser sends its local epoch time via `GET /time?e=<unix_sec>` to align log timestamps with wall-clock time.

### Serial Commands (115200 baud)

| Key | Action |
|---|---|
| `s` | Toggle real / simulated data |
| `1` / `2` | Set simulation period to 5 min (fast state-machine check) / 60 min (predictor check) |
| `m` | Mute / unmute buzzer (**toggle**; in scripts, send `l` first to inspect current state) |
| `l` | Print true pin levels for LEDs, mute flag, buzzer, and display view |
| `j` | Print JSON identical to web `/data` |
| `f` / `d` | List log files / dump latest 800 B of current log |
| `k` | Insert a `# MARK` line into the log (to mark condition changes during experiments) |
| `e<unix_sec>` | Sync wall-clock time via serial, e.g., `e1793000000` |
| `o` | Read ROM independently using the third-party OneWire library (diagnostic comparison) |
| `x` / `r` / `t` / `y` | 1-Wire diagnostics: full-pin scan / transaction test / sample-point scan / slow scan |
| `w` | **Watchdog self-test**: intentionally blocks for 25 s; board should reset at 20 s (`reset=TASK_WDT` on boot proves it works) |
| `z` | **Fail-safe self-test**: injects air-channel fault (equivalent to unplugging AHT20); enters `FAIL` after 30 s; press again to recover |
| `n` | Cloud uplink & push status: `[mqtt]` + `[notify]` (`cfg/sent/fail/last_code`) |
| `p` / `P` | Manual mobile push test: lowercase `p` tests normal channels, uppercase `P` tests tiered `ALARM/FAIL` full channels |
| `a` | **Actuation layer**: print mode, output level, pin, and wired status for fan / AC / dehumidifier / spare relay |
| `F` / `C` / `H` / `R` | Cycle fan / AC / dehumidifier / spare relay through `OFF → AUTO → ON` |
| `t` | Toggle "actuators wired" flag (simulates connected relays so pins actually drive HIGH/LOW) |

> `o/x/r/t/y` block for several to tens of seconds and are **only available within the first 5 minutes after boot** (to prevent stalling sampling and alarms during normal operation); requests after 5 minutes are rejected with a message.

### Mobile Multi-Channel Push Alerts (Non-Blocking on Core 0)

In addition to the local buzzer and cloud dashboard, the board pushes alerts directly to mobile devices without a PC (`src/notify.h`):

- **Dual-Core Isolation, Zero Blocking**: `loop()` (Core 1) only enqueues messages in microseconds; HTTPS requests run in a dedicated FreeRTOS task on Core 0 (12 KB stack), so network timeouts never slow down sampling, buzzer cadence, or trigger the watchdog.
- **Tiered Multi-Channel Delivery**: Configure `PUSHPLUS_TOKEN` (and optional `PUSHPLUS_CHANNELS` / `PUSHPLUS_ALARM_CHANNELS`) in local `include/secrets.h` to support WeChat (`wechat`), App (`app`), browser extension (`extension`), email (`mail`), plus escalation to SMS (`sms`) and voice call (`voice`) on severe overheating/faults. Also supports `WEBHOOK_URL` for Feishu / DingTalk / WeCom bots.
- **Anti-Spam & Integrity Tagging**: Triggered on state transitions with a 5 min cooldown per severity level; severity escalation (e.g., `WARNING → ALARM / FAIL`) bypasses cooldown immediately. Simulation mode automatically tags titles and bodies with `[SIM]` and includes the current dashboard IP.

### Cloud Uplink (IoT)

Beyond the LAN dashboard, the board publishes the **exact same JSON** over MQTT for remote monitoring and auditability.

```bash
cp include/secrets.example.h include/secrets.h   # Fill in Wi-Fi / hotspot SSID and password
pio run -t upload
```

- Default broker: `broker.emqx.io:1883` (public test broker, no account required); to use a private EMQX instance, change `MQTT_HOST` in `src/uplink.h`.
- Topics: `overheat/<chip_id>/state`; Last Will and Testament (LWT) topic `overheat/<chip_id>/lwt`, which notifies subscribers with `offline` if the board loses power.
- Cadence: one message every 5 s, identical in payload to `/data` (**single source of truth across all three endpoints**, see `docs/report/E6-cloud-uplink.md`).
- **Network loss does not affect local operation**: Wi-Fi failure only marks the cloud badge offline on the web UI; alarms and LittleFS logging continue uninterrupted.
- PC subscriber: `python tools/mqtt_sub.py --minutes 10`
- Demo dashboard: `python tools/cloud_dash.py --port 8080` → open `http://127.0.0.1:8080`
- Mobile devices can "Add to Home Screen" (PWA). Note that Service Worker registration requires HTTPS, so offline caching is inactive over LAN HTTP.

### Actuation Layer (Reserved Pins, Controllable via Web UI)

Four slots are assigned to four standard GPIOs, each with its own web card and three modes: **OFF / AUTO / ON**.

| Slot | Pin | Behavior in AUTO |
|---|---|---|
| Fan | G18 | Turns ON upon entering `WARNING`; stays ON for 5 min after returning to `NORMAL` before turning OFF |
| AC | G21 | Turns ON only in `ALARM` (high power draw; excluded from early warning) |
| Dehumidifier | G3 | Turns ON when dew point ≥ 20 °C and warming rate > 0.02 °C/min (activates only when muggy, not merely hot) |
| Spare Relay | G10 | Inactive in `AUTO`; reserved for user-wired light / exhaust fan / shade |

Three safety rules:

1. **All OFF at boot**, and marked "Not Wired" by default—when no actuator is connected, the web UI explicitly shows "Reserved" instead of pretending the AC is running.
2. **Interlock**: Turning OFF the fan or AC during `WARNING`/`ALARM` is blocked unless confirmed via the web UI's two-step confirmation (`/act?...&c=1`).
3. **5 min minimum off-hold**: Prevents rapid cycling near thresholds.

Without physical relays, pressing `t` over serial enables the "wired" simulation flag so `a`/`F` visibly toggle real pin levels. To connect real relays, wire `G18/G21/G3/G10` to the relay module's `IN` pins with a shared `GND`.

### States & Fail-Safe

| State | Meaning | Green LED | Red LED | Buzzer (when unmuted) |
|---|---|---|---|---|
| `NORMAL` | Air temp < 27 °C | Solid ON | OFF (solid ON if crossing predicted within 10 min) | Early warning only: 1 long beep every 10 s |
| `WARNING` | ≥ 27 °C (exits below 26.5 °C) | 1 Hz slow blink | 1 Hz slow blink | 1 short beep every 5 s |
| `ALARM` | ≥ 29.5 °C (exits below 29.0 °C) | OFF | 5 Hz fast blink | 0.2 s ON / 0.3 s OFF |
| `FAIL` | **No valid air-channel reading for 30 s** (sensor disconnected/hung) | OFF | 2.5 Hz blink | Double short beep every 5 s |

**Watchdog**: If `loop()` stalls for 20 s, the hardware task watchdog resets the MCU, reporting `reset=TASK_WDT` on line 2 of the boot log. Note that Arduino 3.x defaults to `loopTaskWDTEnabled=false`, so the framework does not feed the watchdog automatically; the firmware explicitly calls `esp_task_wdt_reset()` on every iteration of `loop()`.

`FAIL` is the single most important safety feature on this device: **a broken sensor must never silently report "NORMAL."**
See [`docs/SAFETY.md`](docs/SAFETY.md) (failure modes table) and [`docs/report/E5-failsafe.md`](docs/report/E5-failsafe.md) (fault-injection experiments).

### Log Export

```bash
python tools/dump_log.py                      # Fetch all logs and merge into data/log_merged_*.csv
python tools/soak_log.py --minutes 30 --no-sim # Unattended soak test + automated health checks
```

Log format: `/log/bNNNN.csv` (`NNNN` is the boot index; reboots never overwrite previous logs), one row every 5 s:
`t,T,RH,LUX,EXT,WBGT,HI,SL,ETA,MODE,SIM,P,CF`.
`t` is **seconds since boot** (the board has no RTC, so wall-clock time is unavailable until synced). Once time is synced, a `# WALLSYNC` anchor line is inserted, and `dump_log.py` uses it to convert earlier rows to wall-clock timestamps.

---

## 8. Directory Structure

```
src/
  main.cpp        Acquire → evaluate state → predict → output (OLED/web/buzzer/LED/log/WDT)
  metrics.h       WBGT / Heat Index / Dew Point / Wet-bulb
  comfort.h       Dew-point thermal comfort classification
  predictor.h     10 min sliding-window OLS slope + ETA countdown (warmup/hysteresis/23 °C floor)
  ds18b20.h       DS18B20 driver (OneWire library, CRC + plausibility checks)
  ds1wire.h       Manual 1-Wire diagnostic tool (troubleshooting only; not used for readings)
  bmp280.h        Custom I2C driver for BMP280/BME280 (Bosch integer compensation)
  logger.h        LittleFS CSV logging + wall-clock sync + export
  actuator.h      4-channel actuator abstraction (Fan/AC/Dehum/Relay + interlock & 5 min hold)
  uplink.h        Non-blocking MQTT cloud uplink (AP+STA, LWT offline will, 1200 B buffer)
  notify.h        Dedicated Core 0 FreeRTOS push-alert task (PushPlus 5 channels + Webhook)
  pwa.h           Web App Manifest / SVG icon / Service Worker
  webui.h         Web dashboard (single-file HTML/JS embedded in firmware + Field Demo Debug bar)
  sim_source.h    Simulated temperature source (heating/cooling cycle + noise)
tools/            Capture / fitting / replay / soak / export / MQTT dashboard scripts
docs/report/      Experiment records & evidence ledger (E1–E6, evidence.md, figures, raw CSVs)
docs/hardware/    Wiring guide and breadboard continuity test
docs/STATUS.md    Development log: progress, pitfalls, next steps
data/             Measured data (CSVs/plots; some gitignored)
```

---

## 9. Experiments & Evidence

| Experiment | Summary | Conclusion |
|---|---|---|
| [E1 Step Response](docs/report/E1-step-response.md) | 24 min natural cooling of hot water measured with DS18B20; first-order model fit | τ = 38.9 min, R² = 0.9977, RMSE = 0.31 °C (proves first-order model fits real thermal processes well) |
| [E2 Predictor Replay](docs/report/E2-predictor-replay.md) | Replay predictor on RC curve family + real cup curve | τ = 30/60 min gives 13.0–13.7 min lead time; exposed 3 defects (high slope threshold missing large τ, sample-count vs. time window, cold-start false alarms), all fixed |
| [E3 Stability Soak](docs/report/E3-stability.md) | Unattended continuous soak + LittleFS logging & wall-clock sync | Zero unexpected resets, zero dropped samples, stable cadence and wall-clock reconstruction |
| [E4 Air Thermal Inertia](docs/report/E4-air-thermal.md) | Continuous indoor air-channel monitoring | Smooth temperature/comfort tracking; dew-point and barometric noise within datasheet specs |
| [E5 Fail-Safe & Watchdog](docs/report/E5-failsafe.md) | Air-channel dropout fault injection (30 s) + 25 s WDT stall test | Enters `FAIL` with audio-visual alert at 30 s; hardware `TASK_WDT` reset recovers at 20 s |
| [E6 Cloud Uplink](docs/report/E6-cloud-uplink.md) | Same-window comparison of local serial CSV vs. MQTT cloud stream | Max deviation **0.0000 °C** (temp), 0.05 % (RH), 0.05 hPa (pressure) — true single-source telemetry |
| [evidence.md](docs/report/evidence.md) | Claim → Evidence → Location ledger + defense Q&A | Clearly separates "real measurements" from "synthetic data" |

Regenerate all report figures and data copies in one command: `python tools/make_report_assets.py`

---

## 10. Known Limitations

1. **Time axis is seconds since boot** (no RTC/NTP); wall-clock conversion relies on sync anchors.
2. The predictor uses first-order linear extrapolation, valid only for gradual warming without active cooling; sudden drafts or AC activation may cause brief mispredictions (mitigated by 3 s dwell + 0.5 °C hysteresis).
3. **Cup τ = 39 min ≠ room τ (typically 1–3 h)**; E1 only validates that a first-order model fits real thermal decay, not that the room shares the same τ.
4. Without airspeed, radiant temperature, clothing insulation, or metabolic rate sensors, **PMV/PPD is not computed**; WBGT uses the indoor non-radiative approximation.
5. No CO₂ sensor; indoor air quality is inferred indirectly from temperature, humidity, and comfort level.
6. Single-node operation; the onboard AP web dashboard covers LAN only (MQTT provides remote telemetry).
7. DS18B20 is display-only and excluded from all state/alarm logic (liquid/surface temperature is a different physical quantity from room air temperature).

---

## 11. Replication Checklist

- [ ] Test breadboard continuity first using `breadboard-continuity.md` (check if power rails are split left/right)
- [ ] Connect OLED only → self-test should show `0x3C found` + `[ OK ] OLED`
- [ ] Add AHT20 → both `0x38` and `0x77` appear
- [ ] Add BH1750 → `0x23`
- [ ] Connect DS18B20 (G6 + 10 kΩ pull-up) → `[ OK ] DS18B20 count=1`
- [ ] Connect buzzer (G7) → two short beeps on boot
- [ ] Connect LEDs (G15 Red / G16 Green, each with 110 Ω in series)
- [ ] Connect button (G17 → GND) → short press switches page, long press mutes
- [ ] Connect to `OverheatNode` AP → live chart visible at http://192.168.4.1
- [ ] Send `s` over serial to enable simulation → within 8 minutes, observe full cycle `NORMAL → WARNING → ALARM → WARNING → NORMAL`

**Add only one device per step**, and check serial output immediately after each addition. Previously, plugging in four devices at once wasted two days because it was impossible to tell which device caused the failure.
