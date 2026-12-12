// ============================================================================
//  overheating — Overheating Warning Node (Main Firmware)
//
//  Hardware: ESP32-S3 N16R8 + AHT20 (Temp/RH) + BH1750 (Lux) + BMP280 (Pressure)
//            + DS18B20 (Contact/Liquid Temp) + SSD1306 OLED + Active Buzzer + Red/Green LEDs + Button
//
//  This firmware performs four tasks (in dataflow order):
//    1. Acquisition: Air temp/RH/lux/pressure via I2C + contact temp via 1-Wire, at 1 s intervals;
//    2. Assessment: Heat Index / WBGT / Dew Point / Comfort level (metrics.h, comfort.h);
//    3. Prediction: 10-min sliding-window least-squares slope -> ETA in minutes to cross 27 C (predictor.h);
//    4. Output: 3-page OLED rotation + Web dashboard (board SoftAP) + Buzzer/LED + LittleFS logging.
//
//  Three inviolable design constraints (read before modifying):
//    * State machine, alarms, and prediction use ONLY air temperature. DS18B20 measures
//      water or object surfaces and is display-only (explicitly decoupled from alarms/prediction).
//    * All I/O must be non-blocking: 11-bit temp conversion takes 375 ms, HTTP requests take tens of ms;
//      any delay() slows down the alarm cadence (measured buzzer frequency drops by half).
//    * When real data is unavailable, display "n/a" / no data; never substitute stale or fabricated values
//      (OLED, Web UI, and CSV share the same source of truth).
// ============================================================================
#include <Arduino.h>
#include <esp_task_wdt.h>   // Watchdog: auto-reset if main loop hangs
#include <Wire.h>
#include <WiFi.h>
#include <WebServer.h>
#include <U8g2lib.h>
#include <Adafruit_SHT4x.h>   // SHT40 fallback channel (AHT20 takes priority, see init_air_sensor)
#include <Adafruit_AHTX0.h>
#include <BH1750.h>
#include <OneWire.h>          // 1-Wire bit-banging library: actually used to read DS18B20
#include "ds1wire.h"          // Manual bit-banging, used only for bus diagnostics (see file header)
#include "ds18b20.h"          // DS18B20 readout wrapper (library timing + two-stage verification)
#include "metrics.h"          // Heat Index / WBGT / Dew Point
#include "bmp280.h"           // 0x77 barometer (onboard BMP280/BME280 on the AHT20 module)
#include "comfort.h"          // Translates metrics into human-readable comfort levels (e.g. Muggy/Dry)
#include "sim_source.h"       // Simulated thermal disturbance for testing state machine without a heat source
#include "predictor.h"        // Slope + threshold-crossing ETA countdown
#include "webui.h"            // Web dashboard HTML/JS
#include "pwa.h"              // PWA manifest / icon / offline shell
#include "logger.h"           // LittleFS flash logging
#include "uplink.h"           // MQTT cloud uplink (optional; offline does not affect local loop)
#include "notify.h"           // Mobile alert push (Core 0 background non-blocking task, optional)
#include "actuator.h"         // Actuator layer: fan / AC / dehumidifier / spare relay (reserved)

// ---------------------------------------------------------------------------
//  Pinout — edit only here. Verify against physical wiring before compiling.
// ---------------------------------------------------------------------------
//  Left header counting down from RST: 4, 5, 6, 7 — four consecutive signal pins, no need to reach mid-board 8/9.
#define PIN_SDA      4      // I2C SDA (OLED / AHT20 / BH1750 / BMP280 in parallel)
#define PIN_SCL      5      // I2C SCL
#define PIN_DS18B20  6      // 1-Wire data pin (10k pull-up to 3V3, see docs/hardware/wiring.md)
#define PIN_BUZZER   7      // Active buzzer, active-high
#define PIN_BTN      17     // Tactile switch: other side to GND, internal pull-up, reads LOW when pressed
#define PIN_LED_R    15     // Red LED (via 110 ohm to GND): warning/alarm
#define PIN_LED_G    16     // Green LED (via 110 ohm to GND): system status

// Contact probe (DS18B20) has its own limits: it measures water/surface, not room air,
// so it cannot share the 27/29.5 C room heat-stress thresholds.

// Hotspot: board acts as its own AP. Connect phone to this SSID and open http://192.168.4.1
#define AP_SSID  "OverheatNode"
#define AP_PASS  "overheat123"

// Two display controller variants selectable at build time: default SSD1306; use env:esp32-s3-devkitc-1-sh1106 if blank/garbled
#if defined(OLED_SH1106)
U8G2_SH1106_128X64_NONAME_F_HW_I2C oled(U8G2_R0, /*reset=*/U8X8_PIN_NONE);
#define OLED_CTRL_NAME "SH1106"
#else
U8G2_SSD1306_128X64_NONAME_F_HW_I2C oled(U8G2_R0, /*reset=*/U8X8_PIN_NONE);
#define OLED_CTRL_NAME "SSD1306"
#endif

Adafruit_SHT4x sht4;
Adafruit_AHTX0  aht20;
BH1750        bh(0x23);

// ---------------------------------------------------------------------------
//  Self-test status
// ---------------------------------------------------------------------------
struct SelfTest {
  bool sht_ok   = false;
  bool bh_ok    = false;
  bool ds_ok    = false;
  bool oled_ok  = false;
  bool buzzer   = false;
  uint8_t ds_n  = 0;
  char sht_sn[24] = "--";
  char ds_rom[24] = "--";
} st;

float t_sht = NAN, rh = NAN, lux = NAN, t_ds = NAN;
float p_pa = NAN;            // Barometric pressure (Pa). Remains NAN if BMP280 is disconnected; never fabricated.
static bool bmp_ready = false;
static int  g_bmp_fail = 0;

// Derived metrics (recomputed after each sampling round)
float hi_v = NAN, wbgt_v = NAN, dew_v = NAN;

// Air temperature: only from the air temp/RH sensor (AHT20 / SHT40).
// The probe measures water or surfaces and must never be treated as room temp — otherwise
// dipping the probe in hot water would trigger a false "room overheating" alarm.
//
// g_air_inject_fail: fault-injection switch for serial 'z' command to verify fail-safe behavior.
// Always false in normal operation; forces air_temp() to return NAN, equivalent to AHT20 disconnect.
static bool  g_air_inject_fail = false;
static float air_temp() { return g_air_inject_fail ? NAN : t_sht; }

// Contact probe temperature (water / object surface), independent channel and limits
static float contact_temp() { return t_ds; }

// Simulation mode: allows testing upper-layer logic before hardware arrives
bool     g_sim_on = false;
SimSource g_sim_src;

// Mute switch: unmuted by default (buzzer sounds per state); press 'm' over serial to mute anytime
bool g_mute = false;

// View mode: air channel (AHT20/SHT40) and contact channel (DS18B20) are viewed separately,
// toggled by the breadboard button. Only the air channel drives room heat-stress evaluation.
enum ViewMode { VIEW_AIR, VIEW_CONTACT };
static ViewMode g_view = VIEW_AIR;

// Button state (G17 internal pull-up, other side to GND, reads LOW when pressed)
static bool     g_btn_down       = false;
static uint32_t g_btn_ms         = 0;
static bool     g_btn_long_fired = false;

// Prediction layer: lead time for pre-warning. 10 min is explainable and leaves time to react.
#define PRED_HORIZON_MIN 10.0f
#define PRED_MIN_TEMP_C  23.0f   // Lower-bound gate: no pre-warning below 23 C to avoid winter power-on self-heating false alarms
static Predictor g_pred;
static bool      g_pred_active = false;   // Whether currently in pre-warning state
static float     g_pred_min    = NAN;     // Estimated minutes until crossing WARN threshold
static uint32_t  g_pred_ms     = 0;       // Timestamp of last prediction log print

// ---------------------------------------------------------------------------
//  I2C
// ---------------------------------------------------------------------------
// Active I2C pins. If self-test detects swapped SDA/SCL, they are auto-swapped and remembered.
static int g_sda = PIN_SDA;
static int g_scl = PIN_SCL;

static bool i2c_present(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

static void i2c_begin() {
  Wire.end();
  Wire.begin(g_sda, g_scl);
  Wire.setClock(100000);
}

static uint8_t i2c_scan_raw() {
  uint8_t n = 0;
  for (uint8_t a = 0x08; a < 0x78; a++) {
    if (i2c_present(a)) {
      Serial.printf("       0x%02X found\n", a);
      n++;
    }
  }
  return n;
}

static void i2c_bus_idle_report() {
  Wire.end();

  // (a) Disable internal pull-ups and check if external pull-ups hold the lines high.
  //     When modules are soldered and powered, their 4.7k/10k pull-ups read 1 here.
  //     Reading 0 or jitter => open circuit between pin and module (unsoldered, loose, wrong row).
  pinMode(g_sda, INPUT);
  pinMode(g_scl, INPUT);
  delay(20);
  int s_ext = digitalRead(g_sda), c_ext = digitalRead(g_scl);

  // (b) Idle level with internal pull-ups: 0 indicates a hard short to GND (miswired/shorted)
  pinMode(g_sda, INPUT_PULLUP);
  pinMode(g_scl, INPUT_PULLUP);
  delay(10);
  int sda = digitalRead(g_sda), scl = digitalRead(g_scl);

  // (c) Cross-short test: pull SDA low and check if SCL follows, and vice versa.
  //     Reads 0 if both wires are on the same breadboard row or shorted together.
  pinMode(g_sda, OUTPUT); digitalWrite(g_sda, LOW);
  pinMode(g_scl, INPUT_PULLUP);
  delay(5);
  int scl_follow = digitalRead(g_scl);
  pinMode(g_scl, OUTPUT); digitalWrite(g_scl, LOW);
  pinMode(g_sda, INPUT_PULLUP);
  delay(5);
  int sda_follow = digitalRead(g_sda);
  pinMode(g_sda, INPUT);
  pinMode(g_scl, INPUT);

  Serial.printf("[wire] ext pull-up (int off): SDA=%d SCL=%d  1=pull-up/powered on module\n", s_ext, c_ext);
  Serial.printf("[wire] int pull-up idle      : SDA=%d SCL=%d  expect 1,1\n", sda, scl);
  Serial.printf("[wire] short check SDA/SCL   : %d/%d       expect 1,1 (0=shorted or same row)\n",
                scl_follow, sda_follow);

  i2c_begin();
}

static void i2c_scan() {
  i2c_bus_idle_report();
  Serial.printf("[i2c] scan 0x08..0x77 (SDA=G%d SCL=G%d)\n", g_sda, g_scl);
  uint8_t n = i2c_scan_raw();

  if (!n) {
    // Most subtle wiring mistake: SDA/SCL swapped. Pull-ups are fine, no shorts, idle 1/1, yet zero ACKs.
    Serial.printf("[i2c] no ACK, retrying with swapped SDA/SCL (SDA=G%d SCL=G%d)\n", g_scl, g_sda);
    int t = g_sda; g_sda = g_scl; g_scl = t;
    i2c_begin();
    n = i2c_scan_raw();
    if (n) {
      Serial.println("[i2c] *** confirmed SDA/SCL swapped, auto-swapped for this session ***");
    } else {
      t = g_sda; g_sda = g_scl; g_scl = t;
      i2c_begin();
      Serial.println("       no I2C devices found");
      Serial.println("       check: 1) module VCC has 3.3V  2) common GND");
      Serial.println("              3) SDA/SCL seated firmly and on the right rows");
      Serial.println("              4) breadboard power rails are split in the middle; power both halves");
    }
  }
}

// ---------------------------------------------------------------------------
//  Device initialization (non-blocking on failure; hot-plug retries later)
// ---------------------------------------------------------------------------
// Air temp/RH: AHT20 (0x38) takes priority, falling back to SHT40 (0x44).
// They have different APIs; g_air_kind tracks which is online for reads and reconnects.
static int g_air_kind = 0;   // 0=none 1=AHT20 2=SHT40

static void init_sht4() {
  // ---- AHT20 priority (module switched in 2026-10, fixed address 0x38) ----
  if (i2c_present(0x38)) {
    if (aht20.begin(&Wire)) {
      sensors_event_t he, te;
      if (aht20.getEvent(&he, &te)) {
        g_air_kind = 1;
        st.sht_ok  = true;
        snprintf(st.sht_sn, sizeof(st.sht_sn), "%.2fC/%.1f%%", te.temperature,
                 he.relative_humidity);
        Serial.printf("[ OK ] AHT20  SN=%s\n", st.sht_sn);
        return;
      }
      Serial.println("[FAIL] AHT20 at 0x38 but empty reading (CRC/bus issue)");
    } else {
      Serial.println("[FAIL] AHT20 at 0x38 but begin() failed");
    }
  }

  // ---- SHT40 (0x44) ----
  if (!sht4.begin(&Wire)) {
    g_air_kind = 0;
    st.sht_ok  = false;
    Serial.println("[FAIL] air temp/RH sensor no response (neither AHT20 0x38 nor SHT40 0x44)");
    return;
  }
  sht4.setPrecision(SHT4X_HIGH_PRECISION);
  sht4.setHeater(SHT4X_NO_HEATER);

  // Read once immediately: library checks CRC internally; success confirms bus and chip health
  sensors_event_t he, te;
  bool got = sht4.getEvent(&he, &te);
  if (!got) {
    g_air_kind = 0;
    st.sht_ok  = false;
    Serial.println("[FAIL] SHT40 initialized but empty reading (CRC/bus issue)");
    return;
  }
  snprintf(st.sht_sn, sizeof(st.sht_sn), "%.2fC/%.1f%%", te.temperature, he.relative_humidity);
  g_air_kind = 2;
  st.sht_ok  = true;
  Serial.printf("[ OK ] SHT40  SN=%s\n", st.sht_sn);
}

static void init_bh1750() {
  // GY-302 defaults ADDR to GND = 0x23; if ADDR is pulled high, address is 0x5C
  uint8_t addr = i2c_present(0x23) ? 0x23 : (i2c_present(0x5C) ? 0x5C : 0x00);
  if (!addr) {
    st.bh_ok = false;
    Serial.println("[FAIL] BH1750 no response (0x23/0x5C)");
    return;
  }
  st.bh_ok = bh.begin(BH1750::CONTINUOUS_HIGH_RES_MODE, addr, &Wire);
  Serial.printf("[%s] BH1750 addr=0x%02X\n", st.bh_ok ? " OK " : "FAIL", addr);
}

// ---- DS18B20 physical-layer self-test (presence check only, no data read) ----
// Data reads go through ds18b20.h (OneWire library timing); here we do three quick checks in a few ms:
//   1) Disable internal pull-up and read level -- answers whether the external pull-up is connected;
//   2) Enable internal pull-up and read idle   -- answers whether the bus is shorted to GND;
//   3) Send a reset pulse and check presence   -- answers whether any device is on the line.
// Do NOT use ds1wire.h to read bytes here: its manual timing cannot read bytes reliably (see ds1wire.h
// header comment) and would print 0xFF, misleadingly suggesting a dead sensor.
static void ds18b20_bus_report() {
  const int pin = PIN_DS18B20;

  pinMode(pin, INPUT);            // Disable internal pull-up: relies on external resistor to reach HIGH
  delay(5);
  int ext_pull = digitalRead(pin);

  pinMode(pin, INPUT_PULLUP);
  delay(5);
  int idle = digitalRead(pin);

  bool presence = ow_presence(pin);   // Reset pulse, ~1 ms

  Serial.printf("[1-wire] ext_pull=%d idle=%d presence=%s\n", ext_pull, idle,
                presence ? "yes" : "no");
  if (ext_pull == 0)
    Serial.println("         DQ is LOW with internal pull-up off: missing 10k pull-up or shorted to GND");
  else if (idle == 0)
    Serial.println("         idle pulled LOW: VCC/GND reversed, or DQ shorted to GND");
  else if (!presence)
    Serial.println("         bus level OK but no device ACK: probe unpowered / DQ not on G6 / probe faulty");
}

// Probe pin is determined at init: defaults to G6, auto-tries other pins if unrecognized.
// Female DuPont connectors on G6 loosen over time (search passes but read fails); switching pins fixes it.
static int g_ds_pin = PIN_DS18B20;

static bool ds_try_pin(int pin) {
  pinMode(pin, INPUT_PULLUP);
  delay(3);
  float t = 0.0f;
  ds_lib_set_resolution(pin, 11);   // 0.125 C / 375 ms, see ds18b20.h
  bool ok = ds_lib_read_temp(pin, t);   // Presence alone is not enough; must read a valid temperature
  return ok && t > -100.0f && t < 125.0f;
}

static void init_ds18b20() {
  bool found = ds_try_pin(g_ds_pin);
  if (!found) {
    // Scan available pins: avoid I2C 4/5 (pinMode tears down I2C peripheral, killing OLED/AHT20),
    // LEDs 15/16, button 17, buzzer 7 (pinMode alters their output state and flickers LEDs),
    // USB 19/20, strapping 0/45/46, and PSRAM 33~37.
    //
    // Key: try only ONE pin per call (round-robin). Earlier versions scanned all 20 pins at once,
    // each doing an 11-bit conversion (400 ms), stalling the main loop for 8 s every 10 s when
    // no probe was attached — freezing sampling, alarm cadence, LEDs, and Web UI.
    static const int cand[] = {6,  18, 8,  3,  10, 1,  2,  11, 12,
                               13, 14, 21, 38, 47, 48, 39, 40, 41, 42, 9};
    static const int cand_n  = (int)(sizeof(cand) / sizeof(cand[0]));
    static int       ci      = 0;

    int pin = cand[ci];
    ci = (ci + 1) % cand_n;

    if (pin != g_ds_pin && ow_presence(pin)) {   // Spend 1 ms checking presence before spending 400 ms reading
      if (ds_try_pin(pin)) {
        g_ds_pin = pin;
        found    = true;
        Serial.printf("[ds] auto-detected: probe on G%d\n", g_ds_pin);
      }
    }
  }

  if (!found) {
    st.ds_n  = 0;
    st.ds_ok = false;
    st.ds_rom[0] = '\0';
    static bool warned = false;
    if (!warned) {
      warned = true;
      Serial.println("[FAIL] DS18B20 not found (10k pull-up to 3V3 on G6? probe connected?)");
      Serial.println("       will silently poll one candidate pin every 10 s; auto-detects when plugged");
    }
    i2c_begin();                      // Restore I2C after touching other pins during scan
    return;
  }

  st.ds_n  = 1;
  st.ds_ok = true;
  uint8_t rom[8];
  if (ds_lib_read_rom(g_ds_pin, rom)) {
    snprintf(st.ds_rom, sizeof(st.ds_rom), "%02X%02X%02X%02X", rom[0], rom[1], rom[2], rom[3]);
  }
  i2c_begin();                        // Restore I2C (1-Wire touched another pin)
  Serial.printf("[ OK ] DS18B20 count=1 first_ROM=%s pin=G%d\n", st.ds_rom, g_ds_pin);
}

static void init_oled() {
  st.oled_ok = i2c_present(0x3C) || i2c_present(0x3D);
  if (!st.oled_ok) {
    Serial.println("[FAIL] OLED no response (0x3C/0x3D)");
    return;
  }
  oled.begin();
  // U8g2 HW-I2C init calls Wire.begin() with no args, resetting ESP32 pins to board defaults (8/9)
  // and stealing our 4/5 pins — so we must reclaim them right here.
  i2c_begin();                       // Use g_sda/g_scl (may have been auto-swapped)
  oled.setBusClock(400000);
  // Fill screen then clear: distinguishes "panel not lit" from "lit but no text"
  oled.clearBuffer();
  oled.drawBox(0, 0, 128, 64);
  oled.sendBuffer();
  delay(250);
  oled.clearBuffer();
  oled.setFont(u8g2_font_9x15_tf);
  oled.drawStr(0, 20, "OVERHEAT NODE");
  oled.setFont(u8g2_font_6x10_tf);
  oled.drawStr(0, 38, "self test ...");
  oled.sendBuffer();
  Serial.printf("[ OK ] OLED 128x64 (%s)\n", OLED_CTRL_NAME);
}

// ---------------------------------------------------------------------------
//  Sensor readouts
// ---------------------------------------------------------------------------
// Mark offline after 3 consecutive read failures: set t_sht/rh to NAN and flag offline,
// otherwise the screen freezes on the last good reading (DS18B20 once froze at 32.8 C).
static int g_air_fail = 0;
static void read_sht4() {
  if (!st.sht_ok) return;
  sensors_event_t he, te;
  bool ok = false;
  if (g_air_kind == 1)      ok = aht20.getEvent(&he, &te);
  else if (g_air_kind == 2) ok = sht4.getEvent(&he, &te);

  if (ok) {
    t_sht = te.temperature;
    rh    = he.relative_humidity;
    g_air_fail = 0;
  } else if (++g_air_fail >= 3) {
    t_sht = NAN;
    rh    = NAN;
    st.sht_ok = false;              // Let the 10 s retry logic re-initialize
    Serial.println("[air] 3 consecutive read failures, marked offline (clearing stale value)");
  }
}

static int g_lux_fail = 0;
static void read_bh1750() {
  if (!st.bh_ok) return;
  float l = bh.readLightLevel();
  if (l >= 0) {
    lux = l;
    g_lux_fail = 0;
  } else if (++g_lux_fail >= 3) {
    lux = NAN;
    st.bh_ok = false;
    Serial.println("[lux] 3 consecutive read failures, marked offline");
  }
}

// Pressure: likewise never keep stale values. Set NAN on failure; screen shows --.
static void read_bmp280() {
  if (!bmp_ready) return;
  float pa = NAN, tc = NAN;
  if (bmp280_read(pa, tc)) {
    p_pa = pa;
    g_bmp_fail = 0;
  } else if (++g_bmp_fail >= 3) {
    p_pa = NAN;
    bmp_ready = false;
    Serial.println("[bmp] 3 consecutive read failures, pressure shown as --");
  }
}

// DS18B20 readout diagnostics: early versions kept the previous value on read failure, so a loose
// wire froze the last reading on screen (measured frozen at 32.75 C, looking like normal data).
// Now consecutive failures mark it offline, and prolonged identical readings are flagged over serial.
static float    g_ds_last_raw = NAN;
static int      g_ds_fail     = 0;
static int      g_ds_same     = 0;
static uint32_t g_ds_log_ms   = 0;
static uint32_t g_ds_ok_total = 0;   // Cumulative success/failure counts -> link quality
static uint32_t g_ds_bad_total = 0;
static uint32_t g_ds_reinit_ms = 0;

static bool     g_ds_pending  = false;   // Conversion started; fetch result after 375 ms
static uint32_t g_ds_conv_ms  = 0;

static void read_ds18b20() {
  if (!st.ds_ok) return;

  // 1) Pending conversion waited >= 400 ms -> fetch result (~2 ms, non-blocking)
  if (g_ds_pending && millis() - g_ds_conv_ms >= 400) {
    g_ds_pending = false;
    float t = -127.0f;
    if (ds_lib_fetch_temp(g_ds_pin, t) && t > -100.0f) {
      g_ds_ok_total++;
      g_ds_fail = 0;
      if (!isnan(g_ds_last_raw) && fabsf(t - g_ds_last_raw) < 0.001f)
        g_ds_same++;
      else
        g_ds_same = 0;
      g_ds_last_raw = t;
      t_ds          = t;

      if (millis() - g_ds_log_ms >= 10000) {
        g_ds_log_ms = millis();
        uint32_t tot = g_ds_ok_total + g_ds_bad_total;
        Serial.printf("[ds] t=%.2f C same=%d link=%lu/%lu (%.0f%%)",
                      (double)t, g_ds_same, (unsigned long)g_ds_ok_total,
                      (unsigned long)tot, tot ? 100.0 * g_ds_ok_total / tot : 0.0);
        // Note: in still air, readings often stay identical for >10 min (common at 12-bit resolution),
        // so threshold is ~15 min. Earlier 2 min threshold caused constant false "stalled" alerts in a quiet room.
        if (g_ds_same > 900)
          Serial.print("  <- unchanged for 15 min: sensor may be stalled");
        Serial.println();
      }
    } else {
      g_ds_bad_total++;
      if (g_ds_bad_total % 5 == 1)
        Serial.printf("[ds] read fail #%lu stage=%d (1=reset 2=pre-read-reset 3=CRC 4=invalid-data)\n",
                      (unsigned long)g_ds_bad_total, g_ds_err);
      if (++g_ds_fail >= 3) {
        t_ds = NAN;
        st.ds_ok = false;            // Mark offline so OLED square & WebUI dot turn off immediately
        g_ds_fail = 0;
        g_ds_pending = false;
        Serial.println("[ds] 3 consecutive read failures, marked offline (loose wire / missing 10k pull-up / bad probe)");
        return;
      }
    }
  }

  // 2) No pending conversion -> start next one immediately (a few ms), fetched after 375 ms above
  if (!g_ds_pending && st.ds_ok) {
    if (ds_lib_start_convert(g_ds_pin)) {
      g_ds_pending = true;
      g_ds_conv_ms = millis();
    } else {
      g_ds_bad_total++;
      if (++g_ds_fail >= 3) {
        t_ds = NAN;
        st.ds_ok = false;            // Catch hot-unplug where 1-Wire reset fails before fetch
        g_ds_fail = 0;
        Serial.println("[ds] 3 consecutive start-convert failures, marked offline (hot-unplugged / loose wire)");
      }
    }
  }
}

// ---------------------------------------------------------------------------
//  Thresholds and state machine
// ---------------------------------------------------------------------------
// 27 / 29.5 C are provisional starting points for indoor heat stress, not final values:
// Hong Kong indoor AC-failure ranges roughly fall here; will calibrate by quantiles after two weeks of field data.
#define TH_WARN_ON   27.0f
#define TH_WARN_OFF  26.5f
#define TH_ALARM_ON  29.5f
#define TH_ALARM_OFF 29.0f
#define DWELL_MS     3000      // Must remain past threshold for 3 s before switching, filtering transient jitter

// MODE_FAIL = fail-safe state: air channel has no valid reading (unplugged, I2C hung, dead chip).
// Why a dedicated state instead of holding the previous state:
//   Silently holding NORMAL tells the user "everything is fine" when the sensor is dead — the most dangerous failure mode.
//   Observed previously: when DS18B20 reads failed, old code kept the stale 32.8 C value for two days.
enum Mode { MODE_NORMAL = 0, MODE_WARN, MODE_ALARM, MODE_FAIL };

static Mode     g_mode = MODE_NORMAL;

// Actuator interlock needs to know if an alarm is currently active. Read-only; does not mutate state.
int g_mode_int() { return (int)g_mode; }
static Mode     g_pending = MODE_NORMAL;
static uint32_t g_pending_since = 0;
static float    g_trend_ref = NAN;      // Temperature 10 s ago, used for trend arrow
static uint32_t g_trend_ms = 0;
static uint32_t g_state_ms = 0;         // Timestamp when current state was entered

static const char* mode_name(Mode m) {
  switch (m) {
    case MODE_ALARM: return "ALARM";
    case MODE_WARN:  return "WARNING";
    case MODE_FAIL:  return "FAIL";
    default:         return "NORMAL";
  }
}

// Fail-safe: enter MODE_FAIL if air channel has no valid reading for 30 s consecutively.
// 30 s is a compromise — a single AHT20 glitch (occasional I2C NACK) should not alarm, nor should it wait minutes.
#define AIR_FAIL_MS 30000UL
static uint32_t g_air_fail_since = 0;

static void update_failsafe(float t_air) {
  uint32_t now = millis();
  if (isnan(t_air)) {
    if (g_air_fail_since == 0) {
      g_air_fail_since = now;
    } else if (g_mode != MODE_FAIL && now - g_air_fail_since >= AIR_FAIL_MS) {
      Serial.printf("[fail] air channel no valid reading for %.0f s -> entering fail-safe\n",
                    (double)((now - g_air_fail_since) / 1000UL));
      g_mode        = MODE_FAIL;
      g_pending     = MODE_FAIL;
      g_state_ms    = now;
    }
  } else {
    if (g_mode == MODE_FAIL) {
      Serial.println("[fail] air channel recovered -> back to NORMAL (threshold evaluation resumed)");
      g_mode     = MODE_NORMAL;
      g_pending  = MODE_NORMAL;
      g_state_ms = now;
    }
    g_air_fail_since = 0;
  }
}

// Two-stage state machine with hysteresis + dwell time:
//   hard to enter and hard to exit, preventing oscillation near thresholds every couple seconds.
static void update_mode(float t) {
  if (isnan(t)) return;                 // No valid temp -> leave state machine untouched (failure handled by update_failsafe)
  if (g_mode == MODE_FAIL) return;      // Recovery from FAIL is handled by update_failsafe to avoid duplication

  Mode target = g_mode;
  if (g_mode == MODE_ALARM) {
    if (t < TH_ALARM_OFF) target = (t < TH_WARN_OFF) ? MODE_NORMAL : MODE_WARN;
  } else if (g_mode == MODE_WARN) {
    if (t >= TH_ALARM_ON)     target = MODE_ALARM;
    else if (t < TH_WARN_OFF) target = MODE_NORMAL;
  } else {
    if (t >= TH_ALARM_ON)     target = MODE_ALARM;
    else if (t >= TH_WARN_ON) target = MODE_WARN;
  }

  if (target == g_mode) { g_pending = g_mode; return; }
  if (target != g_pending) { g_pending = target; g_pending_since = millis(); return; }

  if (millis() - g_pending_since >= DWELL_MS) {
    Mode old = g_mode;
    g_mode = target;
    g_state_ms = millis();
    Serial.printf("[state] %s -> %s   (%.2f C)", mode_name(old), mode_name(g_mode), t);
    Serial.println();
  }
}



// ---- Task Watchdog Timer (TWDT) --------------------------------------------
// Why needed: ESP32's worst failure is not a crash, but a silent hang — e.g. I2C pulled low,
// Wire blocks forever, loop() never returns, OLED freezes on the last frame with green LED lit,
// looking normal while sampling has stopped for tens of minutes. WDT resets the board after 20 s unfed.
// Why 20 s: normal loop takes <50 ms, so 20 s means a true hang; yet it leaves headroom over
// diagnostic commands (all-pin / sample-point sweeps taking tens of seconds).
#define WDT_TIMEOUT_MS 20000

static void wdt_setup() {
  esp_task_wdt_config_t cfg = {};
  cfg.timeout_ms     = WDT_TIMEOUT_MS;
  cfg.idle_core_mask = 0;          // Do not watch idle tasks (otherwise busy CPU triggers false reset)
  cfg.trigger_panic  = true;       // Trigger panic reset on timeout rather than just logging
  // IDF5: reconfigure if already initialized, otherwise init; trying both is simplest
  if (esp_task_wdt_init(&cfg) != ESP_OK) esp_task_wdt_reconfigure(&cfg);
  esp_task_wdt_add(NULL);          // Subscribe current task (loop task)
  Serial.printf("[wdt] watchdog enabled: resets if unfed for %d s\n", WDT_TIMEOUT_MS / 1000);
}

// Diagnostic commands (pin/sample-point sweeps) block for seconds to tens of seconds, stalling sampling/alarms.
// Allowed only within the boot window to prevent accidentally halting a live monitoring node.
static bool diag_allowed() {
  if (millis() <= 300000UL) return true;
  Serial.println("[diag] diagnostic commands only available within 5 min of boot (they block sampling); reboot to run");
  return false;
}

// Single exit point for buzzer: also counts total activations so the host can verify cadence silently
static uint32_t g_buzz_on_total = 0;
static bool     g_buzz_level    = false;
static void buzz_write(bool on) {
  if (on && !g_buzz_level) g_buzz_on_total++;
  g_buzz_level = on;
  digitalWrite(PIN_BUZZER, on ? HIGH : LOW);
}

// Alarm output: fully non-blocking; never call delay() or sampling cadence will break
static void alarm_service() {
  uint32_t now = millis();
  // Global mute: keep quiet during debug/demo.
  // Press 'm' over serial anytime to unmute and resume state-driven beeps.
  if (g_mute) {
    buzz_write(false);
    return;
  }
  // Note: contact channel (DS18B20 for liquid/surface) is display-only and excluded from alarms/prediction.
  // It does not measure room air; triggering "overheat" on it causes false alarms (e.g. 77 C hot-water test).
  if (g_mode == MODE_FAIL) {
    // Fault alert: double short beep per 5 s period, distinct from threshold alarm (long) and pre-warning (single).
    // Must not stay silent when sensor fails — silence could be misread as "room is fine".
    uint32_t ph = now % 5000;
    buzz_write(ph < 120 || (ph > 300 && ph < 420));
    return;
  }
  if (g_mode == MODE_NORMAL) {
    // Pre-warning: temperature has not crossed threshold yet, but current slope will cross it.
    // "One beep per 10 s" distinguishes pre-warning from threshold-crossed "short chirp per 5 s" without looking at screen.
    buzz_write(g_pred_active && (now % 10000) < 150);
    return;
  }
  if (g_mode == MODE_WARN) {
    buzz_write((now % 5000) < 80);                  // Short alert chirp every 5 s
    return;
  }
  buzz_write((now % 500) < 200);                     // 200 ms ON / 300 ms OFF
}

// Status LEDs: Green = system status, Red = warning/alarm. Both wired via 110 ohm to GND, active-high.
// LEDs are unaffected by mute — mute only silences audio; status must remain visible.
//   NORMAL: Green solid ON, Red OFF (unless predictor expects crossing within 10 min -> Red solid ON)
//   WARN  : Green 1 Hz slow blink, Red 1 Hz slow blink
//   ALARM : Green OFF, Red 5 Hz fast blink (visibly flashing red from afar)
static void led_service() {
  uint32_t now = millis();
  bool g_on, r_on;
  if (g_mode == MODE_FAIL) {
    // Fault: Green OFF, Red 2.5 Hz steady blink (half the 5 Hz alarm rate, visually distinct)
    g_on = false;
    r_on = (now % 400) < 200;
  } else if (g_mode == MODE_ALARM) {
    g_on = false;
    r_on = (now % 200) < 100;
  } else if (g_mode == MODE_WARN) {
    g_on = (now % 1000) < 500;
    r_on = (now % 1000) < 500;
  } else {
    g_on = true;
    r_on = g_pred_active;
  }
  digitalWrite(PIN_LED_G, g_on ? HIGH : LOW);
  digitalWrite(PIN_LED_R, r_on ? HIGH : LOW);
}

// ---------------------------------------------------------------------------
//  Display
// ---------------------------------------------------------------------------
// Four tiny squares at top-right = 4-channel sensor health (filled=online, hollow=offline),
// fixed order: AHT20 / BH1750 / DS18B20 / OLED (documented in docs/STATUS.md)
static void draw_sensor_dots() {
  bool ok[4] = { st.sht_ok, st.bh_ok, st.ds_ok, st.oled_ok };
  for (int i = 0; i < 4; i++) {
    int x = 104 + i * 6;
    if (ok[i]) oled.drawBox(x, 1, 4, 4);
    else       oled.drawFrame(x, 1, 4, 4);
  }
}

// Large temperature readout + unit + trend triangle. Show "n/a" when missing:
// drawing "--.-" in a 58pt font renders as "- - . -" and looks like a broken screen.
static void draw_big_temp(float t, float d) {
  char b[24];
  if (isnan(t)) {
    oled.setFont(u8g2_font_logisoso24_tf);
    oled.drawStr(0, 40, "n/a");
    return;
  }
  oled.setFont(u8g2_font_logisoso24_tf);
  snprintf(b, sizeof(b), "%.1f", (double)t);
  oled.drawStr(0, 40, b);
  int w = oled.getStrWidth(b);
  oled.setFont(u8g2_font_9x15_tf);
  oled.drawStr(w + 1, 39, "\xb0""C");      // deg C

  if (!isnan(d)) {                          // Trend indicator right next to the number: up/down/flat
    int ax = 98, ay = 36;
    if (d > 0.2f)       oled.drawTriangle(ax, ay, ax + 13, ay, ax + 6, ay - 9);
    else if (d < -0.2f) oled.drawTriangle(ax, ay - 9, ax + 13, ay - 9, ax + 6, ay);
    else                oled.drawBox(ax + 1, ay - 4, 10, 3);
  }
}

// Bottom progress bar: distance from current value to channel threshold (empty left, full right)
static void draw_meter(float v, float lo, float hi) {
  const int bx = 52, bw = 74, by = 47, bh = 8;   // Bottom at y=54, leaving room below for LIM label
  oled.drawFrame(bx, by, bw, bh);
  if (isnan(v)) return;
  float f = (v - lo) / (hi - lo);
  if (f < 0) f = 0;
  if (f > 1) f = 1;
  int fw = (int)((bw - 2) * f + 0.5f);
  if (fw > 0) oled.drawBox(bx + 1, by + 1, fw, bh - 2);
}

static void draw_page_main() {
  if (!st.oled_ok) return;

  char b[40];
  bool blink = (millis() / 400) % 2;
  float tM = air_temp();

  oled.clearBuffer();
  oled.setFont(u8g2_font_6x10_tf);
  oled.drawStr(0, 9, "AHT20  AIR");
  if (g_sim_on) oled.drawStr(70, 9, "SIM");
  draw_sensor_dots();

  draw_big_temp(tM, isnan(g_trend_ref) ? NAN : tM - g_trend_ref);

  oled.drawLine(0, 45, 127, 45);

  oled.setFont(u8g2_font_6x10_tf);
  if (isnan(tM)) {
    oled.drawStr(0, 56, "NO AHT20");
    oled.setFont(u8g2_font_5x7_tf);
    oled.drawStr(0, 63, "check I2C wiring");
  } else {
    const char* nm = mode_name(g_mode);
    int w = oled.getStrWidth(nm);
    if (g_mode == MODE_NORMAL) {
      oled.drawStr(0, 58, nm);
    } else if (g_mode == MODE_FAIL || g_mode == MODE_WARN || blink) {
      // Fault state also blinks (same visual language as WARN/ALARM: inverted + blink)
      oled.drawBox(0, 48, w + 6, 13);
      oled.setDrawColor(0);
      oled.drawStr(3, 58, nm);
      oled.setDrawColor(1);
    }
    draw_meter(tM, 18.0f, TH_WARN_ON);
    oled.setFont(u8g2_font_5x7_tf);
    if (g_pred_active) snprintf(b, sizeof(b), "ETA %.1fm", (double)g_pred_min);
    else               snprintf(b, sizeof(b), "LIM %.1f", (double)TH_WARN_ON);
    oled.drawStr(128 - oled.getStrWidth(b), 62, b);
  }

  oled.sendBuffer();
}

// Page 2: heat-stress indices. Show n/a when humidity is missing rather than faking WBGT
// with dry-bulb temperature — fabricated data in a report would be an incident.
static void draw_page_env() {
  if (!st.oled_ok) return;
  char b[40];

  oled.clearBuffer();
  oled.setFont(u8g2_font_6x10_tf);
  oled.drawStr(0, 9, "HEAT STRESS");
  draw_sensor_dots();

  struct Row { const char* k; float v; };
  Row rows[3] = { {"WBGT", wbgt_v}, {"HI", hi_v}, {"DEW", dew_v} };
  for (int i = 0; i < 3; i++) {
    int y = 24 + i * 11;
    oled.setFont(u8g2_font_6x10_tf);
    oled.drawStr(2, y, rows[i].k);
    if (isnan(rows[i].v)) snprintf(b, sizeof(b), "n/a");
    else                  snprintf(b, sizeof(b), "%.1f\xb0""C", (double)rows[i].v);
    oled.setFont(u8g2_font_7x13_tf);
    oled.drawStr(44, y + 1, b);
    // End-of-row indicator block: filled = above common threshold for this index
    float lim = (i == 0) ? 28.0f : (i == 1) ? 30.0f : 20.0f;
    if (!isnan(rows[i].v) && rows[i].v >= lim) oled.drawBox(116, y - 7, 5, 8);
  }

  // Bottom row of 3 values: centered in each third, one space between label and number
  oled.setFont(u8g2_font_5x7_tf);
  const char* foot[3];
  char f0[16], f1[16], f2[16];
  if (isnan(t_sht)) { snprintf(f0, sizeof(f0), "T n/a"); }
  else              { snprintf(f0, sizeof(f0), "T %.1f", (double)t_sht); }
  if (isnan(rh))    { snprintf(f1, sizeof(f1), "RH n/a"); }
  else              { snprintf(f1, sizeof(f1), "RH %.0f", (double)rh); }
  if (isnan(lux))   { snprintf(f2, sizeof(f2), "LUX n/a"); }
  else              { snprintf(f2, sizeof(f2), "LUX %.0f", (double)lux); }
  foot[0] = f0; foot[1] = f1; foot[2] = f2;
  for (int i = 0; i < 3; i++) {
    int w  = oled.getStrWidth(foot[i]);
    int x0 = (128 * i) / 3;
    int x1 = (128 * (i + 1)) / 3;
    oled.drawStr(x0 + (x1 - x0 - w) / 2, 62, foot[i]);
  }
  oled.sendBuffer();
}

// Page 3: contact probe channel. Measures water or object surface, not room air,
// so it has its own limits (45 / 60 C) and never feeds the room heat-stress state machine.
static void draw_page_contact() {
  if (!st.oled_ok) return;
  float c = contact_temp();

  oled.clearBuffer();
  oled.setFont(u8g2_font_6x10_tf);
  oled.drawStr(0, 9, "DS18B20 PROBE");
  draw_sensor_dots();

  draw_big_temp(c, NAN);

  oled.drawLine(0, 45, 127, 45);

  // Contact channel is display-only, no threshold alarm: it measures liquid/surface, not room air,
  // so room thresholds have no physical meaning here (probe reached 77 C in hot-water test with room fine).
  // Divider is at y=45, leaving 19 px below: two 5x7 lines (8 px each) fit cleanly.
  // Previously drawing 6x10 "CONTACT TEMP" (y=58) and right-aligned 5x7 "liquid / surface" (y=62)
  // in the same band without horizontal separation caused them to overlap.
  oled.setFont(u8g2_font_5x7_tf);
  if (isnan(c)) {
    oled.drawStr(0, 55, "NO PROBE");
    oled.drawStr(0, 63, "DS18B20 + 10k pullup");
  } else {
    oled.drawStr(0, 55, "CONTACT TEMP");
    oled.drawStr(0, 63, "liquid / surface");
  }

  oled.sendBuffer();
}

static uint8_t g_page = 0;

// Page 3 (comfort): shows one label + three supporting metrics, no mental math needed.
// Criteria in src/comfort.h: dew-point tiers (ASHRAE 55), temp tiers aligned with state machine thresholds.
static void draw_page_comfort() {
  if (!st.oled_ok) return;
  char b[40];
  Comfort cf = comfort_of(air_temp(), dew_v);

  oled.clearBuffer();
  oled.setFont(u8g2_font_6x10_tf);
  oled.drawStr(0, 9, "COMFORT");
  draw_sensor_dots();

  // Large text: centered label
  oled.setFont(u8g2_font_logisoso24_tf);
  int w = oled.getStrWidth(cf.ascii);
  oled.drawStr((128 - w) / 2, 42, cf.ascii);

  oled.drawLine(0, 46, 127, 46);

  oled.setFont(u8g2_font_5x7_tf);
  if (isnan(dew_v)) snprintf(b, sizeof(b), "DEW n/a");
  else              snprintf(b, sizeof(b), "DEW %.1fC", (double)dew_v);
  int x = 0;
  oled.drawStr(x, 55, b);
  if (isnan(p_pa)) snprintf(b, sizeof(b), "P n/a");
  else             snprintf(b, sizeof(b), "P %.0fhPa", (double)(p_pa / 100.0f));
  oled.drawStr(128 - oled.getStrWidth(b), 55, b);

  // Bottom row: Temp / RH / Lux, indicating online status per source (n/a means genuinely absent)
  if (isnan(t_sht)) snprintf(b, sizeof(b), "T n/a");
  else              snprintf(b, sizeof(b), "T %.1f", (double)t_sht);
  oled.drawStr(0, 63, b);
  if (isnan(rh)) snprintf(b, sizeof(b), "RH n/a");
  else           snprintf(b, sizeof(b), "RH %.0f", (double)rh);
  oled.drawStr(46, 63, b);
  if (isnan(lux)) snprintf(b, sizeof(b), "LUX n/a");
  else            snprintf(b, sizeof(b), "LUX %.0f", (double)lux);
  oled.drawStr(88, 63, b);

  oled.sendBuffer();
}

// Button: short press toggles Air / Contact view; 3 s long press toggles mute.
// Fully non-blocking, using press/release edges + 30 ms debounce, no delay().
static void button_service() {
  uint32_t now = millis();
  bool down = (digitalRead(PIN_BTN) == LOW);

  if (down && !g_btn_down) {                       // Press edge
    g_btn_down = true;
    g_btn_ms = now;
    g_btn_long_fired = false;
  } else if (down && g_btn_down && !g_btn_long_fired && now - g_btn_ms >= 3000) {
    g_btn_long_fired = true;                       // Reached 3 s: toggle mute
    g_mute = !g_mute;
    Serial.printf("[btn] long press -> %s\n", g_mute ? "MUTED" : "UNMUTED");
  } else if (!down && g_btn_down) {                // Release edge
    g_btn_down = false;
    if (!g_btn_long_fired && now - g_btn_ms >= 30) {
      g_view = (g_view == VIEW_AIR) ? VIEW_CONTACT : VIEW_AIR;
      Serial.printf("[btn] short press -> %s view\n", g_view == VIEW_AIR ? "AIR" : "CONTACT(DS18B20)");
    }
  }
}

static void draw_ui() {
  if (!st.oled_ok) return;
  if (g_view == VIEW_CONTACT) {   // Contact channel holds the screen until button switches back to rotation
    draw_page_contact();
    return;
  }
  if (g_page == 0) draw_page_main();
  else if (g_page == 1) draw_page_env();
  else                  draw_page_comfort();
}

// ---------------------------------------------------------------------------
//  Web dashboard (AP mode, no external internet required)
// ---------------------------------------------------------------------------
static WebServer http(80);
static bool      g_ap_on = false;

static const char* jnum(char* out, size_t n, float v) {
  if (isnan(v)) snprintf(out, n, "null");
  else          snprintf(out, n, "%.2f", (double)v);
  return out;
}

// 4-channel sensor online bitmap, fixed order: A=AHT20 air / B=BH1750 lux / D=DS18B20 probe / O=OLED
static const char* sensor_bits() {
  static char s[5];
  s[0] = st.sht_ok  ? '1' : '0';
  s[1] = st.bh_ok   ? '1' : '0';
  s[2] = st.ds_ok   ? '1' : '0';
  s[3] = st.oled_ok ? '1' : '0';
  s[4] = 0;
  return s;
}

// Web UI and serial 'j' command share the exact same JSON — guarantees screen and web show identical numbers.
static void build_json(char* b, size_t n) {
  char a[16], r[16], l[16], e[16], w[16], h[16], d[16], t[16], s[16], p[16];
  char act_buf[200];
  act_json(act_buf, sizeof(act_buf));
  // Without air temp, warming rate is meaningless; send null so the dashboard does not show a false "+0.00 steady"
  float sl = isnan(air_temp()) ? NAN : g_pred.slope_per_min();
  snprintf(b, n,
           "{\"t\":%s,\"rh\":%s,\"lux\":%s,\"ext\":%s,\"wbgt\":%s,\"hi\":%s,\"dew\":%s,"
           "\"p\":%s,\"cf\":\"%s\",\"cfz\":\"%s\","
           "\"eta\":%s,\"sl\":%s,\"mode\":\"%s\",\"mute\":%s,\"sim\":%s,\"up\":%lu,"
           "\"warn\":%.1f,\"alarm\":%.1f,\"akind\":%d,\"sens\":\"%s\",\"fail\":%s,"
           "\"mqtt\":\"%s\",\"sent\":%lu,\"ip\":\"%s\",\"ntf\":%lu,\"inj\":%s,\"act\":%s}",
           jnum(a, sizeof(a), air_temp()), jnum(r, sizeof(r), rh), jnum(l, sizeof(l), lux),
           jnum(e, sizeof(e), contact_temp()), jnum(w, sizeof(w), wbgt_v),
           jnum(h, sizeof(h), hi_v), jnum(d, sizeof(d), dew_v),
           jnum(p, sizeof(p), isnan(p_pa) ? NAN : p_pa / 100.0f),
           comfort_of(air_temp(), dew_v).ascii, comfort_of(air_temp(), dew_v).zh,
           jnum(t, sizeof(t), g_pred_active ? g_pred_min : NAN),
           jnum(s, sizeof(s), sl), mode_name(g_mode),
           g_mute ? "true" : "false", g_sim_on ? "true" : "false",
           (unsigned long)(millis() / 1000),
           (double)TH_WARN_ON, (double)TH_ALARM_ON, g_air_kind, sensor_bits(),
           (g_mode == MODE_FAIL || isnan(air_temp())) ? "true" : "false",
           uplink_state_str(), (unsigned long)g_up_sent,
           g_up_wifi ? WiFi.localIP().toString().c_str() : "",
           (unsigned long)g_ntf_sent,
           g_air_inject_fail ? "true" : "false", act_buf);
}

// Callback for uplink.h: cloud receives the exact same JSON as the Web UI (single source of truth)
static bool build_json_for_uplink(char* b, size_t n) {
  build_json(b, n);
  return true;
}

static void handle_data() {
  char b[900];
  build_json(b, sizeof(b));
  http.sendHeader("Cache-Control", "no-store");
  http.send(200, "application/json", b);
}

static void handle_root() {
  http.sendHeader("Cache-Control", "no-store");
  http.send_P(200, "text/html; charset=utf-8", WEBUI_HTML);
}

static void handle_mute() {
  g_mute = !g_mute;
  Serial.printf("[web] buzzer -> %s\n", g_mute ? "MUTED" : "UNMUTED");
  http.send(200, "application/json", g_mute ? "{\"mute\":true}" : "{\"mute\":false}");
}

// Single CSV row formatter: serial, flash, and web download all use this to prevent format drift
static void format_csv(char* b, size_t n) {
  snprintf(b, n,
           "%lu,T=%.2f,RH=%.1f,LUX=%.1f,EXT=%.2f,WBGT=%.2f,HI=%.2f,SL=%.2f,ETA=%.1f,"
           "%s,SIM=%d,P=%.1f,CF=%s",
           (unsigned long)(millis() / 1000),
           isnan(t_sht) ? -999.0f : t_sht,
           isnan(rh) ? -999.0f : rh,
           isnan(lux) ? -999.0f : lux,
           isnan(t_ds) ? -999.0f : t_ds,
           isnan(wbgt_v) ? -999.0f : wbgt_v,
           isnan(hi_v) ? -999.0f : hi_v,
           isnan(t_sht) ? -999.0f : g_pred.slope_per_min(),
           g_pred_active ? (double)g_pred_min : -999.0f,
           mode_name(g_mode), g_sim_on ? 1 : 0,
           isnan(p_pa) ? -999.0f : p_pa / 100.0f,
           comfort_of(air_temp(), dew_v).ascii);
}

// True transaction test: reset -> READ ROM (0x33) -> verify CRC8 -> convert -> read scratchpad.
// Presence alone is insufficient: weak pull-up + wire capacitance can also read LOW at 70 us.
// Only a CRC-verified ROM code proves a real DS18B20 is responding.
static void wire_transaction_test(int pin) {
  ow_presence_profile(pin, "G6 profile");
  ow_probe_dump(pin);

  uint8_t rom[8] = {0};
  bool pres = ow_reset(pin);
  Serial.printf("[tx] G%d reset=%s\n", pin, pres ? "presence" : "no-presence");
  bool crc_ok = ow_read_rom(pin, rom);
  Serial.printf("[tx] ROM = %02X %02X %02X %02X %02X %02X %02X %02X  CRC=%s\n",
                rom[0], rom[1], rom[2], rom[3], rom[4], rom[5], rom[6], rom[7],
                crc_ok ? "OK" : "FAIL");
  if (rom[0] != 0x28) Serial.println("[tx] first byte != 0x28 (DS18B20 family code); may not be DS18B20");
  if (!crc_ok) { Serial.println("[tx] verdict: no valid device"); return; }
  float t = NAN;
  bool ok = ds_lib_read_temp(pin, t);
  Serial.printf("[tx] temp read=%s  t=%.2f C\n", ok ? "OK" : "FAIL", ok ? t : 0.0f);
}

// Full-pin scan: identifies where DQ might have been misplugged.
// For every safe GPIO, does two checks:
//   1) Disable internal pull-up and read level -> pins with external 10k pull-up read 1
//   2) Send a 1-Wire reset pulse -> pins with a responding device read LOW
// Triggered by serial 'x'; diagnostic only, never runs in main loop.
static void wire_scan_all() {
  // Note: must return to INPUT_PULLUP after reset pulse before sampling.
  // Plain INPUT (floating) holds LOW due to wire capacitance, falsely flagging every pin as "device present".
  // G4/G5 are I2C (SDA/SCL) and must NEVER be included: pinMode tears down I2C,
  // disconnecting AHT20/OLED and potentially hanging reads until WDT resets the board.
  static const int pins[] = {1, 2, 3, 6, 7, 8, 9, 10, 11, 12, 13, 14,
                             15, 16, 17, 18, 21, 38, 39, 40, 41, 42, 45, 46, 47, 48};
  Serial.println("[scan] probing 1-Wire pin by pin (presence=0 indicates device ACK)");
  for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
    // Feed WDT on each pin. esp_task_wdt_delete(NULL) does not reliably unsubscribe;
    // keep WDT active and feed it incrementally during long tasks to avoid false resets.
    esp_task_wdt_reset();
    int pin = pins[i];
    pinMode(pin, INPUT);            // Disable internal pull-up: pins with 10k external pull-up read 1
    delayMicroseconds(500);
    int ext = digitalRead(pin);

    pinMode(pin, OUTPUT);
    digitalWrite(pin, LOW);
    delayMicroseconds(480);
    pinMode(pin, INPUT_PULLUP);     // Release so pull-up raises line; a real device pulls it low here
    delayMicroseconds(70);
    int pres = digitalRead(pin);
    delayMicroseconds(300);
    pinMode(pin, INPUT_PULLUP);

    if (ext == 1 || pres == 0) {
      Serial.printf("[scan] G%-2d ext=%d presence=%d", pin, ext, pres);
      if (pres == 0) Serial.print("  <== device ACK");
      else if (ext == 1) Serial.print("  (ext pull-up)");
      Serial.println();
    }
    pinMode(pin, INPUT);
  }
  // Scan leaves pins as floating INPUT; every used pin must be restored:
  // forgetting button pin (G17) makes it float and read "held down", cycling pages nonstop;
  // leaving buzzer/LED pins as INPUT disables output. Leaving the device broken after diagnostics is worse than the fault.
  pinMode(PIN_BTN,      INPUT_PULLUP);
  pinMode(PIN_DS18B20,  INPUT_PULLUP);
  pinMode(PIN_BUZZER,   OUTPUT); digitalWrite(PIN_BUZZER, LOW);
  pinMode(PIN_LED_R,    OUTPUT); digitalWrite(PIN_LED_R, LOW);
  pinMode(PIN_LED_G,    OUTPUT); digitalWrite(PIN_LED_G, LOW);
  i2c_begin();          // Restore I2C after scan, otherwise OLED and sensors go dark
  Serial.println("[scan] done, I2C restored, BTN/LED/BUZZER restored");
}

// ---------------------------------------------------------------------------
// Provenance written to log header: build timestamp, reset reason, and board MAC.
// All three are essential — when investigating data anomalies, check these first to rule out stale firmware.
static String g_fw_info = "build=? reset=?";
static String build_fw_info() {
  const char* why = "?";
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:  why = "POWERON";   break;   // Normal power-on / reset
    case ESP_RST_EXT:      why = "EXT";       break;   // External reset pin
    case ESP_RST_SW:       why = "SW";        break;   // esp_restart() / post-flash reboot
    case ESP_RST_PANIC:    why = "PANIC";     break;   // Firmware crash
    case ESP_RST_INT_WDT:  why = "INT_WDT";   break;
    case ESP_RST_TASK_WDT: why = "TASK_WDT";  break;
    case ESP_RST_WDT:      why = "WDT";       break;
    case ESP_RST_BROWNOUT: why = "BROWNOUT";  break;   // Insufficient power, common with thin USB cables
    default:               why = "OTHER";     break;
  }
  char mac[13];
  uint64_t m = ESP.getEfuseMac();
  snprintf(mac, sizeof(mac), "%04X%08X", (unsigned)(m >> 32), (unsigned)m);
  String s = String("build=") + __DATE__ + " " + __TIME__ +
             "  reset=" + why + "  mac=" + mac;
  return s;
}

// ---------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  delay(1500);                       // Wait for USB CDC enumeration; do not remove
  g_fw_info = build_fw_info();       // Provenance string for log header
  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);
  pinMode(PIN_BTN, INPUT_PULLUP);    // Other side of button to GND; reads LOW when pressed
  pinMode(PIN_LED_R, OUTPUT);        // Red LED: warning/alarm
  pinMode(PIN_LED_G, OUTPUT);        // Green LED: system status
  digitalWrite(PIN_LED_R, LOW);
  digitalWrite(PIN_LED_G, LOW);

  Serial.println();
  Serial.println("====  OVERHEAT NODE · Thermal Pre-Warning Node  ====");
  Serial.printf("chip  : %s rev%d cores=%d\n", ESP.getChipModel(), ESP.getChipRevision(), ESP.getChipCores());
  Serial.printf("flash : %lu MB\n", (unsigned long)(ESP.getFlashChipSize() / 1048576));
  Serial.printf("psram : %lu MB (free %lu)\n", (unsigned long)(ESP.getPsramSize() / 1048576),
                (unsigned long)ESP.getFreePsram());
  Serial.printf("SDA=%d SCL=%d DS18B20=%d BUZZER=%d\n", PIN_SDA, PIN_SCL, PIN_DS18B20, PIN_BUZZER);

  i2c_begin();
  i2c_scan();

  init_sht4();
  init_bh1750();
  bmp_ready = bmp280_init(&Wire);
  Serial.printf("[%s] BMP280/BME280 barometer 0x77\n", bmp_ready ? " OK " : "FAIL");
  ds18b20_bus_report();
  init_ds18b20();
  init_oled();
  if (logger_begin(g_fw_info.c_str())) {
    Serial.printf("[ OK ] LittleFS log -> /log/b%04lu.csv", (unsigned long)g_log_n);
    Serial.println();
  }
  else                Serial.println("[FAIL] LittleFS mount failed (try power-cycling once)");

  // Buzzer confirmed working (active, active-high). Skip boot beep when muted.
  if (!g_mute) { buzz_write(true); delay(80); buzz_write(false); }
  st.buzzer = true;

  // ---- Hotspot + Web dashboard ----
  WiFi.mode(WIFI_AP);
  g_ap_on = WiFi.softAP(AP_SSID, AP_PASS);
  if (g_ap_on) {
    Serial.printf("[wifi] AP \"%s\" pass %s -> http://%s\n",
                  AP_SSID, AP_PASS, WiFi.softAPIP().toString().c_str());
  } else {
    Serial.println("[wifi] AP start failed (local sampling unaffected)");
  }
  // Cloud uplink: router STA (optional) + MQTT. Placed after AP setup so switching to AP_STA preserves the AP.
  // Missing secrets.h / wrong WiFi / no internet -> only "cloud offline", local loop runs normally.
  uplink_begin();
  notify_begin();
  http.on("/", handle_root);
  http.on("/data", handle_data);
  http.on("/mute", handle_mute);
  http.on("/log", [](){ log_send(http); });        // Download CSV (supports ?f=bNNNN.csv)
  http.on("/logs", [](){                            // File list for export tools
    String js;
    log_list_json(js);
    http.send(200, "application/json", js);
  });
  http.on("/act", [](){                             // Actuator control: ?i=slot&m=0/1/2&c=1 (confirmation)
    int i = http.arg("i").toInt();
    int m = http.arg("m").toInt();
    bool confirm = http.arg("c") == "1";
    int r = act_set_mode(i, (ActMode)m, confirm);
    const char* msg = (r == 0) ? "ok" : (r == 2 ? "locked" : "bad");
    char resp[220];
    char act_buf[200];
    act_json(act_buf, sizeof(act_buf));
    snprintf(resp, sizeof(resp), "{\"r\":\"%s\",\"i\":%d,\"m\":%d,\"act\":%s}",
             msg, i, m, act_buf);
    http.send(200, "application/json", resp);
  });
  http.on("/time", [](){                            // Browser sends its epoch time here
    String e = http.arg("e");
    uint32_t sec = (uint32_t)strtoul(e.c_str(), nullptr, 10);
    logger_sync_time(sec);
    http.send(200, "text/plain", logger_time_synced() ? "ok" : "rejected");
  });
  http.on("/notify/test", [](){                     // One-click mobile push connectivity test (?alarm=1 tests all channels)
    float a = air_temp();
    float sl = isnan(a) ? NAN : g_pred.slope_per_min();
    bool alarm_ch = (http.arg("alarm") == "1");
    bool q = notify_trigger_test(a, rh, wbgt_v, dew_v, sl,
                                 g_pred_active ? g_pred_min : NAN,
                                 comfort_of(a, dew_v).zh, g_sim_on, alarm_ch);
    char resp[160];
    snprintf(resp, sizeof(resp),
             "{\"queued\":%s,\"alarm\":%s,\"cfg\":\"%s\",\"sent\":%lu,\"fail\":%lu,\"last_code\":%d}",
             q ? "true" : "false", alarm_ch ? "true" : "false", notify_cfg_str(),
             (unsigned long)g_ntf_sent, (unsigned long)g_ntf_fail, g_ntf_last_code);
    http.send(200, "application/json", resp);
  });
  http.on("/demo/sim", [](){                        // Offline demo: toggle simulated warming source (same as serial 's')
    g_sim_on = !g_sim_on;
    if (g_sim_on) g_sim_src.reset(millis());        // Always start smoothly from 24.0 C
    g_pred.reset();
    g_pred_active = false;
    Serial.printf("[sim] %s (via web demo bar, prediction window cleared)\n",
                  g_sim_on ? "ON  using simulated data" : "OFF back to real sensors");
    http.send(200, "application/json", g_sim_on ? "{\"sim\":true}" : "{\"sim\":false}");
  });
  http.on("/demo/fail", [](){                       // Offline demo: toggle air-channel fault injection (same as serial 'z')
    g_air_inject_fail = !g_air_inject_fail;
    Serial.printf("[test] air channel fault injection %s (via web demo bar, FAIL expected in 30 s)\n",
                  g_air_inject_fail ? "ON" : "OFF");
    http.send(200, "application/json", g_air_inject_fail ? "{\"inj\":true}" : "{\"inj\":false}");
  });
  // PWA: home screen icon + manifest + offline shell (see src/pwa.h header)
  http.on("/manifest.json", [](){
    http.send_P(200, "application/manifest+json", PWA_MANIFEST);
  });
  http.on("/icon.svg", [](){ http.send_P(200, "image/svg+xml", PWA_ICON); });
  http.on("/sw.js",   [](){
    http.sendHeader("Cache-Control", "no-cache");
    http.send_P(200, "text/javascript", PWA_SW, strlen_P(PWA_SW));
  });
  http.begin();

  // ---- Summary ----
  int ok = st.sht_ok + st.bh_ok + st.ds_ok + st.oled_ok;
  Serial.printf("----\n%d / 4 devices passed\n", ok);
  if (ok == 4) Serial.println("All ready, entering sampling loop.");
  else         Serial.println("Some devices failed: will retry every 5 s in loop (hot-plug supported).");
  Serial.printf("Thresholds: WARN >= %.1f C, ALARM >= %.1f C, dwell %d ms\n",
                (double)TH_WARN_ON, (double)TH_ALARM_ON, DWELL_MS);
  Serial.println("-----------------------------------------------");

  act_begin();   // Actuator layer: 4 slots default OFF, no actuators wired

  wdt_setup();   // Enable last: initial setup (WiFi / first sensor reads) can naturally exceed timeout
}

// Heap health check: the subtlest embedded failure is heap fragmentation / allocation failure after days.
// Prints one line every 5 min so soak-test logs reveal any slow heap leak.
static uint32_t g_mem_ms = 0;
static void mem_service() {
  uint32_t now = millis();
  if (now - g_mem_ms < 300000UL) return;
  g_mem_ms = now;
  uint32_t free_heap = ESP.getFreeHeap();
  uint32_t max_blk   = ESP.getMaxAllocHeap();
  Serial.printf("[mem] free_heap=%u min_free=%u max_block=%u frag=%u%% uptime=%lus\n",
                (unsigned)free_heap, (unsigned)ESP.getMinFreeHeap(), (unsigned)max_blk,
                (unsigned)(free_heap ? (100UL - (100UL * max_blk) / free_heap) : 0),
                (unsigned long)(now / 1000UL));
}

void loop() {
  // Single-iteration duration monitor (normally <50 ms): blocking >1 s slows sampling, alarms, and Web UI.
  // Most direct observability metric for stability — better than guessing why it stalled later.
  uint32_t loop_begin = millis();

  // Serial commands: s = toggle simulated data source (for testing upper logic without hardware)
  //                  m = mute / unmute
  while (Serial.available()) {
    int c = Serial.read();
    if (c == 's' || c == 'S') {
      g_sim_on = !g_sim_on;
      if (g_sim_on) g_sim_src.reset(millis());      // Always start smoothly from 24.0 C
      // Switching data sources must clear the prediction window: a 25-min test on 2026-10-26 showed
      // 6-10 min of simulated points remained after turning sim off, causing a quiet 23.8 C room
      // to report "ETA 8.2 min to 27.0 C" — a misleading false pre-warning from stale data.
      g_pred.reset();
      g_pred_active = false;
      Serial.printf("[sim] %s", g_sim_on ? "ON  using simulated data" : "OFF back to real sensors");
      Serial.println();
      Serial.println("[pred] window cleared (data source changed, old slope invalid)");
    } else if (c == 'm' || c == 'M') {
      g_mute = !g_mute;
      Serial.printf("[buzz] %s", g_mute ? "MUTED" : "UNMUTED");
      Serial.println();
    } else if (c == 'z' || c == 'Z') {
      // Fail-safe self-test: force air_temp() to return NAN, equivalent to unplugging AHT20.
      // After 30 s, should see [fail] enter fail-safe state, FAIL on screen, red LED 2.5 Hz, double short beep.
      g_air_inject_fail = !g_air_inject_fail;
      Serial.printf("[test] air channel fault injection %s (FAIL expected in 30 s)\n",
                    g_air_inject_fail ? "ON" : "OFF");
    } else if (c == 'w' || c == 'W') {
      // Watchdog self-test: intentionally block 25 s (>20 s timeout); board should auto-reset,
      // and boot banner reset= should show the reason (TASK_WDT / INT_WDT / PANIC, etc.).
      Serial.printf("[test] blocking 25 s intentionally; watchdog should reset board after %d s\n", WDT_TIMEOUT_MS / 1000);
      Serial.flush();
      delay(25000);
      Serial.println("[test] not reset -- watchdog did not trigger!");
    } else if (c == '1') {
      g_sim_src.period_ms = 300000;   // 5-min cycle: fast verification of state machine / LEDs / buzzer
      Serial.println("[sim] period -> 5 min (fast, for state-machine verification)");
    } else if (c == '2') {
      g_sim_src.period_ms = 3600000;  // 60-min cycle: slow warming for prediction verification
      Serial.println("[sim] period -> 60 min (slow, for prediction verification)");
    } else if (c == 'a' || c == 'A') {
      act_report();
    } else if (c == 'F') { act_cycle(0);
    } else if (c == 'C') { act_cycle(1);
    } else if (c == 'H') { act_cycle(2);
    } else if (c == 'R') { act_cycle(3);
    } else if (c == 't' || c == 'T') {
      act_toggle_wired();
    } else if (c == 'l' || c == 'L') {
      Serial.printf("[led] G=%d R=%d mode=%s pred=%d mute=%d buzz=%d buzz_on=%lu view=%s\n",
                    (int)digitalRead(PIN_LED_G), (int)digitalRead(PIN_LED_R),
                    mode_name(g_mode), (int)g_pred_active, (int)g_mute,
                    (int)digitalRead(PIN_BUZZER), (unsigned long)g_buzz_on_total,
                    g_view == VIEW_AIR ? "AIR" : "CONTACT");
    } else if (c == 'n' || c == 'N') {
      // Cloud uplink status: at a glance shows unconfigured / WiFi without broker / online
      Serial.printf("[mqtt] state=%s sent=%lu fail=%lu wifi_rssi=%d ip=%s topic=%s\n",
                    uplink_state_str(), (unsigned long)g_up_sent, (unsigned long)g_up_fail,
                    g_up_wifi ? WiFi.RSSI() : 0,
                    g_up_wifi ? WiFi.localIP().toString().c_str() : "-",
                    g_up_topic);
      Serial.printf("[notify] cfg=%s sent=%lu fail=%lu drop=%lu last_code=%d\n",
                    notify_cfg_str(), (unsigned long)g_ntf_sent,
                    (unsigned long)g_ntf_fail, (unsigned long)g_ntf_drop,
                    g_ntf_last_code);
    } else if (c == 'p' || c == 'P') {
      float a = air_temp();
      float sl = isnan(a) ? NAN : g_pred.slope_per_min();
      notify_trigger_test(a, rh, wbgt_v, dew_v, sl,
                          g_pred_active ? g_pred_min : NAN,
                          comfort_of(a, dew_v).zh, g_sim_on, c == 'P');
    } else if (c == 'o' || c == 'O') {
      if (!diag_allowed()) continue;
      // Independent check with third-party OneWire library: separates driver bugs from sensor/wiring issues
      OneWire lib(PIN_DS18B20);
      lib.reset_search();
      uint8_t addr[8];
      bool found = lib.search(addr);
      Serial.printf("[lib] OneWire.search=%s", found ? "yes" : "no");
      if (found) {
        for (int k = 0; k < 8; k++) Serial.printf(" %02X", addr[k]);
        Serial.printf("  crc=%s", OneWire::crc8(addr, 7) == addr[7] ? "OK" : "FAIL");
      }
      Serial.println();
      uint8_t rom2[8] = {0};
      if (lib.reset()) {
        lib.write(0x33, 1);
        for (int k = 0; k < 8; k++) rom2[k] = lib.read();
        Serial.printf("[lib] READ_ROM:");
        for (int k = 0; k < 8; k++) Serial.printf(" %02X", rom2[k]);
        Serial.printf("  crc=%s\n", OneWire::crc8(rom2, 7) == rom2[7] ? "OK" : "FAIL");
      } else {
        Serial.println("[lib] reset no response");
      }
    } else if (c == 'y' || c == 'Y') {
      if (!diag_allowed()) continue;
      ow_slow_sweep(PIN_DS18B20);
      esp_task_wdt_reset();   // Diagnostics themselves can exceed 20 s; feed WDT right after to avoid false hang reset
    } else if (c == 't' || c == 'T') {
      if (!diag_allowed()) continue;
      ow_scan_sample_points(PIN_DS18B20);
      esp_task_wdt_reset();
    } else if (c == 'r' || c == 'R') {
      if (!diag_allowed()) continue;
      wire_transaction_test(PIN_DS18B20);
      esp_task_wdt_reset();
    } else if (c == 'x' || c == 'X') {
      if (!diag_allowed()) continue;
      wire_scan_all();
      esp_task_wdt_reset();
    } else if (c == 'f' || c == 'F') {
      log_report();
    } else if (c == 'd' || c == 'D') {
      log_tail();
    } else if (c == 'j' || c == 'J') {
      char jb[900];
      build_json(jb, sizeof(jb));
      Serial.printf("[json] %s\n", jb);
    } else if (c == 'k' || c == 'K') {
      // Manual marker: used during experiments to align condition changes in CSV afterward
      log_mark("manual");
      Serial.printf("[fs] marker row written (t=%lu s)\n", (unsigned long)(millis() / 1000UL));
    } else if (c == 'e' || c == 'E') {
      // Serial time sync: `e1712345678` (unix seconds). Two uses:
      //   1) Align logs to wall-clock time without a phone/browser;
      //   2) Let automated scripts reproduce the post-sync anchor insertion path without opening the Web UI.
      String digits = "";
      uint32_t t0 = millis();
      while (millis() - t0 < 1500) {
        if (!Serial.available()) { delay(5); continue; }
        char d = (char)Serial.read();
        if (d == '\n' || d == '\r') break;
        if (d >= '0' && d <= '9') digits += d;
      }
      uint32_t sec = (uint32_t)strtoul(digits.c_str(), nullptr, 10);
      logger_sync_time(sec, "serial");
      if (logger_time_synced())
        Serial.printf("[fs] time synced -> %s\n", log_wall_now().c_str());
      else
        Serial.println("[fs] rejected: invalid timestamp (requires unix seconds > 1600000000)");
    }
  }

  // 1 s sampling
  static uint32_t lastSample = 0;
  if (millis() - lastSample >= 1000) {
    lastSample = millis();

    if (g_sim_on) {
      // Simulated data follows the same path: writes to the same globals, transparent to upper layers
      g_sim_src.update(millis());
      t_sht = g_sim_src.t;
      rh    = g_sim_src.rh;
      lux   = g_sim_src.lux;
      // Simulation only drives the air channel. Keep contact channel NAN: no probe is attached,
      // and fabricating a 1.2 C offset would display a nonexistent temperature on screen/web.
      t_ds  = NAN;
    } else {
      read_sht4();
      read_bh1750();
      read_ds18b20();
    }
    // Barometer is real hardware; keep reading in sim mode too (excluded from state machine, comfort note only)
    read_bmp280();

    // Derived metrics: keep NAN when humidity is missing; never substitute temperature
    float t_air = air_temp();
    hi_v   = heat_index_c(t_air, rh);
    wbgt_v = wbgt_indoor_c(t_air, rh);
    dew_v  = dew_point_c(t_air, rh);

    // State machine follows air temperature, never the contact probe:
    // the probe may touch a wall/window and reflect local surface temp, causing false room alarms.
    // Check channel liveness first, then thermal thresholds — reversing order shows NORMAL on a dead sensor.
    update_failsafe(t_air);
    update_mode(t_air);

    // --- Prediction layer --------------------------------------------------
    // Extrapolate using only the past 10 min of data to answer "minutes until crossing".
    g_pred.push(t_air, millis());
    float tau = g_pred.minutes_to(TH_WARN_ON);
    g_pred_min = tau;

    bool was = g_pred_active;
    // Pre-warning applies only before crossing; no prediction needed once already in WARN/ALARM.
    // Hysteresis: arm within 10 min, clear above 10.5 min.
    // Without hysteresis, ETA jittering around 10 min makes red LED/CSV/Web flip every second.
    float limit = g_pred_active ? (PRED_HORIZON_MIN + 0.5f) : PRED_HORIZON_MIN;
    g_pred_active = (g_mode == MODE_NORMAL) && !isnan(t_air) && (t_air >= PRED_MIN_TEMP_C)
                    && !isnan(tau) && tau <= limit;

    if (g_pred_active && !was) {
      Serial.printf("[pred] pre-warning: est. %.1f min to %.1f C (slope %+.2f C/min)",
                    (double)tau, (double)TH_WARN_ON, (double)g_pred.slope_per_min());
      Serial.println();
      g_pred_ms = millis();
    } else if (!g_pred_active && was) {
      Serial.printf("[pred] pre-warning cleared (slope %+.2f C/min)", (double)g_pred.slope_per_min());
      Serial.println();
    } else if (g_pred_active && millis() - g_pred_ms >= 30000) {
      // Log updated estimate every 30 s to inspect whether prediction converges or drifts
      g_pred_ms = millis();
      Serial.printf("[pred] est. %.1f min to %.1f C (slope %+.2f C/min)",
                    (double)tau, (double)TH_WARN_ON, (double)g_pred.slope_per_min());
      Serial.println();
    }

    // --- Mobile alert push (non-blocking enqueue, sent in background on Core 0) ---
    float sl_now = isnan(t_air) ? NAN : g_pred.slope_per_min();
    notify_service((int)g_mode, g_pred_active, t_air, rh, wbgt_v, dew_v,
                   sl_now, g_pred_active ? g_pred_min : NAN,
                   comfort_of(t_air, dew_v).zh, g_sim_on);
  }

  // Update trend baseline every 10 s
  if (millis() - g_trend_ms >= 10000) {
    g_trend_ms = millis();
    float a = air_temp();
    if (!isnan(a)) g_trend_ref = a;
  }

  // Actuator layer: runs on the same 1 s cadence as state machine, using settled thresholds and dew point
  act_service(millis(), (int)g_mode, dew_v, g_pred.slope_per_min());

  alarm_service();
  led_service();
  button_service();
  http.handleClient();     // Handle HTTP requests; short internal timeout avoids stalling sampling
  uplink_service(build_json_for_uplink);   // Cloud uplink: internal timer, no-op when offline

  // Auto-rotate 3 pages every 4 s; paused while viewing contact channel
  static uint32_t lastFlip = 0;
  if (g_view == VIEW_AIR && millis() - lastFlip >= 4000) {
    lastFlip = millis();
    g_page = (g_page + 1) % 3;
  }

  // Refresh OLED every 150 ms (~5 ms full frame at 400 kHz; faster wastes bus bandwidth)
  static uint32_t lastDraw = 0;
  if (millis() - lastDraw >= 150) {
    lastDraw = millis();
    draw_ui();
  }

  // Serial log every 2 s (live human/script view); flash log every 5 s (wear leveling, ~1.6 MB/day)
  static uint32_t lastLog = 0, lastFlash = 0;
  if (millis() - lastLog >= 2000 || millis() - lastFlash >= 5000) {
    bool toSerial = (millis() - lastLog >= 2000);
    bool toFlash  = (millis() - lastFlash >= 5000);
    if (toSerial) lastLog = millis();
    if (toFlash)  lastFlash = millis();

    char row[220];
    format_csv(row, sizeof(row));
    if (toSerial) Serial.println(row);
    if (toFlash)  logger_push(row);
  }

  // Retry disconnected devices every 10 s (hot-plug); avoid repeating the same failure log per device
  static uint32_t lastRetry = 0;
  static bool     ds_warned = false;
  if (millis() - lastRetry >= 10000) {
    lastRetry = millis();
    if (!st.sht_ok)  init_sht4();
    if (!st.bh_ok)   init_bh1750();
    if (!st.ds_ok) {
      bool was = st.ds_ok;
      init_ds18b20();
      if (!st.ds_ok && !ds_warned) {
        ds_warned = true;
        Serial.println("[ds] suppressing retry logs; will auto-detect within 10 s once wired");
      }
      (void)was;
    } else {
      ds_warned = false;
    }
    if (!st.oled_ok) init_oled();
    if (!bmp_ready) bmp_ready = bmp280_init(&Wire);
  }

  // Loop duration accounting: >3 s only happens after running a diagnostic command (restricted to first 5 min).
  uint32_t loop_cost = millis() - loop_begin;
  static uint32_t last_overrun = 0;
  if (loop_cost > 3000 && millis() - last_overrun > 5000) {
    last_overrun = millis();
    Serial.printf("[warn] single loop blocked %lu ms (sampling cadence affected)\n", (unsigned long)loop_cost);
  }

  // Crucial: Arduino 3.x defaults loopTaskWDTEnabled=false, so the framework does not feed WDT for us
  // (loopTaskWDTEnabled is initialized to false in cores/esp32/main.cpp).
  // Since we subscribed via esp_task_wdt_add(NULL), we must feed it every iteration,
  // otherwise normal operation will reset every 20 s.
  esp_task_wdt_reset();
  mem_service();
}
