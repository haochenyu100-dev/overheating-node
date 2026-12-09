# Master Wiring Guide (New Breadboard · From Scratch)

> Prerequisite: You have tested your breadboard per [breadboard-continuity.md](breadboard-continuity.md) and know which columns are continuous and whether the red/blue power rails are split left/right.
>
> **Iron Rule: Add only ONE device at a time, run the serial self-test immediately, and only add the next device after it passes.**
> Previously, two days were wasted because four devices were plugged in at once, making it impossible to isolate the fault.

---

## 0. Pin Assignment (Hardcoded in Firmware; Update `src/main.cpp` If Changed)

| Function | GPIO | Firmware Macro | Notes |
|---|---|---|---|
| I2C SDA | **G4** | `PIN_SDA` | OLED / AHT20 / BMP280 / BH1750 wired in parallel |
| I2C SCL | **G5** | `PIN_SCL` | Same as above |
| DS18B20 DQ | **G6** | `PIN_DS18B20` | 10 kΩ pull-up to 3V3 (installed, ROM=`284F3DDC`) |
| Active Buzzer | **G7** | `PIN_BUZZER` | Active-HIGH trigger |
| Button | **G17** | `PIN_BTN` | Other side to GND, `INPUT_PULLUP` |
| Red LED | **G15** | `PIN_LED_R` | 110 Ω in series; warning/alarm |
| Green LED | **G16** | `PIN_LED_G` | 110 Ω in series; system status |
| Fan Actuator (Reserved) | **G18** | `actuator.h` | `AUTO`: ON at `WARNING`, 5 min hold on recovery |
| AC Actuator (Reserved) | **G21** | `actuator.h` | `AUTO`: ON at `ALARM` only |
| Dehumidifier (Reserved) | **G3** | `actuator.h` | `AUTO`: ON when dew point ≥ 20 °C & slope > 0.02 °C/min |
| Aux Relay (Reserved) | **G10** | `actuator.h` | Manual override, reserved for external loads |

**Do NOT use**: G19/G20 (USB), G0/G45/G46 (strapping pins; pulling low prevents boot), G33–G37 (used by PSRAM).

---

## 1. Module Silkscreens (Read Labels, Never Guess by Position)

| Module | Pins (Check Silkscreen) | I2C Address |
|---|---|---|
| OLED 0.96″ | `GND VCC SCL SDA` | `0x3C` |
| AHT20 (+ BMP280) | `VCC GND SCL SDA` | AHT20 = **`0x38`**, onboard BMP280 = **`0x77`** (verified) |
| GY-302 (BH1750) | `GND VCC SCL SDA (ADDR)` | **`0x23`** (ADDR floating or tied to GND) |
| Active Buzzer | `VCC GND I/O(SIG)` | — |
| Tactile Switch | Two pairs; diagonal pins are the switched pair | — |

> AHT20 and BMP280 are on the **same PCB**, sharing the I2C bus, so two addresses (`0x38` + `0x77`) appear simultaneously.
> This is normal, not a wiring error. The firmware reads both: AHT20 provides temperature/humidity, and BMP280 provides barometric pressure (`src/bmp280.h`).

---

## 2. Recommended Breadboard Layout

```
Red Rail ── 3V3 ──────────────────────────────────────────
Blue Rail ─ GND ──────────────────────────────────────────

 Col:  1  2  3  4 │  6  7  8  9 │ 11 12 13 14 │ 17 18 │ 21 22 23 │ 25 26 27 │ 29 30
      [ AHT20     ]│[ BH1750    ]│[ OLED      ]│[Btn  ]│[LED1+R  ]│[LED2+R  ]│[Buzzer]
Lower: columns f~j are connected within each column for routing (3V3/GND/SCL/SDA)
```

- Each module occupies one group of 4–5 columns; **holes within the same column are connected**, giving one signal per column.
- Run power from the ESP32 to the red/blue rails once, then tap power for each module from the rails.
- If the red/blue rails are split left/right: bridge the gap with a jumper wire, or feed 3V3/GND to both halves.

---

## 3. Step-by-Step Wiring (With Checkpoints)

### Step 1: Power Rails Only

| From | To |
|---|---|
| ESP32 `3V3` | Red rail (any hole) |
| ESP32 `GND` | Blue rail (any hole) |

**Check**: Touch your LED continuity probe across Red rail ↔ Blue rail—it should light up (briefly touch only).
Also verify continuity between the left and right ends of both rails.

### Step 2: OLED Only (Prove the I2C Bus Works)

| OLED | Connect To |
|---|---|
| GND | Blue rail |
| VCC | Red rail |
| SCL | ESP32 **G5** |
| SDA | ESP32 **G4** |

Flash and open serial monitor; expect:

```
[i2c] scan 0x08..0x77 (SDA=G4 SCL=G5)
[i2c] 0x3C found
[ OK ] OLED 128x64 (SSD1306)
```

**Large UI text on the OLED = Step 2 passed.** Do not add anything else until this passes.

### Step 3: AHT20 (Air Temp & Humidity, Primary Channel)

| AHT20 | Connect To |
|---|---|
| VCC | Red rail |
| GND | Blue rail |
| SCL | **G5** (shared with OLED) |
| SDA | **G4** (shared with OLED) |

Expected new serial output:

```
[i2c] 0x38 found
[ OK ] AHT20  SN=25.31C/48.2%
```

`no air` on the OLED should change to a real temperature reading.

### Step 4: BH1750 (Illuminance)

| GY-302 | Connect To |
|---|---|
| VCC | Red rail (3V3, **NOT 5V**) |
| GND | Blue rail |
| SCL | **G5** |
| SDA | **G4** |
| ADDR | Floating (default `0x23`) |

Expected: `[ OK ] BH1750 addr=0x23`, and `LUX` appears on the OLED.

### Step 5: Buzzer + Button + Two LEDs

| Component | Connection |
|---|---|
| Buzzer VCC | Red rail |
| Buzzer GND | Blue rail |
| Buzzer I/O | **G7** |
| Button Pin 1 | **G17** |
| Button Pin 2 | Blue rail (GND) |
| LED1 Long Leg (+) | **G15** via 110 Ω (resistor in G15 column, LED long leg in same column) |
| LED1 Short Leg (−) | Blue rail |
| LED2 Long Leg (+) | **G16** via 110 Ω |
| LED2 Short Leg (−) | Blue rail |

> LED long leg = anode (+). **Connecting directly to 3.3 V without a resistor will burn out the LED and risk damaging the GPIO**; 110 Ω–1 kΩ is safe.

Expected: Buzzer beeps twice at power-on; pressing the button switches OLED pages.

### Step 6: DS18B20 (Contact/Liquid Probe)

| Probe Wire | Connect To |
|---|---|
| Red (VDD) | Red rail |
| Black (GND) | Blue rail |
| Yellow (DQ) | **G6** |
| 10 kΩ resistor | One end to **G6**, other end to **Red rail (3V3)** |

> The 10 kΩ pull-up is mandatory: without it, the bus relies on the MCU's ~45 kΩ internal pull-up and becomes intermittent.

---

## 4. Troubleshooting Order

1. **Does `[i2c] scan` list the target address?** — If not, it is a wiring or power issue, not a code issue.
   The firmware automatically retries with SDA/SCL swapped and prints a message if they are reversed.
2. **Address found, but readings are empty/NaN** — Insufficient power (module rated 3.3–5 V sitting on the 3.3 V margin) or overly long wires.
3. **Nothing found at all** — Verify 3.3 V is actually present on the red rail (touch LED probe across Red ↔ Blue rail).

---

## 5. Current Firmware Support

| Device | Status |
|---|---|
| AHT20 (`0x38`) | ✅ Added in this build, prioritized over SHT40 |
| SHT40 (`0x44`) | ✅ Retained (fallback) |
| BH1750 (`0x23`/`0x5C`) | ✅ |
| OLED SSD1306 (`0x3C`) | ✅ |
| Active Buzzer `G7` | ✅ |
| Button `G17` | ✅ |
| DS18B20 `G6` | ✅ Uses `OneWire` library (`src/ds18b20.h`), ROM=`284F3DDC`, display only |
| BMP280 (`0x77`) | ✅ Custom driver reads barometric pressure (`src/bmp280.h`) |
