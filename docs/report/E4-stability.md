# E4 — 25 min Unattended Real-World Soak Test (Stability & Data Quality)

**Objective**: Answer three questions:
1. Can the firmware run continuously for 25 minutes without rebooting, hanging, or dropping data?
2. Are real sensor readings smooth, free of spikes, freezes, or dropped frames?
3. Is the logging + time-sync + marker pipeline reliable without human intervention?

**Date**: 2026-10-26 17:59–18:24 (UTC+8)
**Environment**: Dormitory at night, real sensors, **simulation disabled**, buzzer muted
**Script**: `python tools/soak_log.py --minutes 25 --no-sim --mute`
**Raw Log**: `data/soak_20261026_1759.log` (gitignored; reproducible with the same command)
**Firmware**: Build after `cd16f2c`; 4/4 devices passed self-test

---

## 1. Method

`tools/soak_log.py` automatically: opens the serial port → syncs wall-clock time if needed → sends `l` (true pin levels) and `j` (JSON identical to web `/data`) every 10 s → sends `k` every 2 min to insert a `# MARK` → evaluates 7 automated health assertions upon completion.

Assertions: zero reboots, CSV row interval ≤ 30 s, time sync succeeded, all MARKs written, zero serial disconnects, state transitions logged, and JSON consistent with CSV at the same second.

## 2. Results (All PASS)

| Metric | Measured |
|---|---|
| Duration | 1496 s (24.9 min) |
| Console CSV rows | 751 (749 real rows + 2 residual sim rows) |
| Max row interval | **2 s** (matches firmware logging cadence; zero dropped frames) |
| Reboots | **0** (boot banner never reappeared) |
| Serial reconnects | **0** |
| Time sync | Succeeded (2026-10-26 17:59:50) |
| `# MARK` | 12 / 12 written |
| DS18B20 link quality | **3512 / 3512 = 100%** |
| Device self-test | 4 / 4 (AHT20 / BH1750 / BMP280 / DS18B20 / OLED) |

**Environmental Statistics (749 Real Rows)**

| Quantity | Range | Mean |
|---|---|---|
| Air Temperature | 23.75 – 23.90 °C | 23.81 °C |
| Humidity | 72.2 – 73.3 % | 72.4 % |
| Illuminance | 2.5 – 6.7 lx | — |
| Barometric Pressure | 1014.50 – 1014.60 hPa | 1014.55 hPa |
| Comfort | `HUMID` throughout (dew point 17.8 °C) | — |
| State | NORMAL 747 / ALARM 4 | — |

Peak-to-peak temperature variation was only 0.15 °C, showing low noise on the AHT20 in a still room (which is why a 10 min OLS slope is required rather than per-second finite differences; see E2).

## 3. Two Real Bugs Exposed (Both Fixed)

### 3.1 Stale slope persisted after switching data sources → false early warning (Severe)

At the start of the soak test, the device was still in simulation mode (T = 31.1 °C, ALARM). After the script disabled simulation, the state machine recovered within 2 s, **but the predictor window was not cleared**: 6–10 minutes of simulated points remained in the buffer, producing:

```
2234,T=23.82,...,SL=0.39,ETA=8.2,NORMAL,SIM=0,...
[pred] Early warning: projected to cross 27.0 C in 8.2 min (slope +0.39 C/min)
```

A quiet 23.8 °C room was flagged as "overheating in 8 minutes." This **persisted for 189 rows (~6.3 minutes)** until the simulated samples aged out of the 10 min window.

**Fix**: Call `g_pred.reset()` on data-source switch and log "window cleared."
**Verification**: Enable sim > 5 min (fill window) → disable sim → within 30 s after clearing, `[pred] Early warning` occurs 0 times and `ETA` remains `-999.0`.

### 3.2 DS18B20 flagged "stalled" after 2 min without change → false alarm

In still air, 12-bit DS18B20 readings naturally stay identical for minutes (18.75 °C held steady here). The old threshold `g_ds_same > 120` (~2 min) printed "sensor may be stalled."

**Fix**: Raised threshold to 900 samples (~15 min) and updated the message to "unchanged for 15 min."

## 4. Limitations (Must Include in Report)

1. The room was **thermally steady** during these 25 min, so WARNING/ALARM did not occur naturally (state transitions are verified via E5/simulation, not this run).
2. The time axis relies on serial time-sync anchors (`e<unix_sec>`); wall-clock sync is lost upon power cycle.
3. Tested on a single node in a single room; brownout recovery, network reconnects, and >24 h burn-in were not tested.
4. Illuminance stayed < 10 lx (lights off at night), so BH1750 was only exercised at the low end.

## 5. Reproduce

```bash
python tools/soak_log.py --minutes 25 --no-sim --mute
```

Output: `data/soak_<timestamp>.log` + automated health summary.
To test the state machine simultaneously, pass `--sim` (enables simulated data automatically).
