# Evidence Ledger · For Report & Defense

This document answers two questions: **where the evidence for each claim lives**, and **which data are real measurements versus synthetic**.
When questioned during a defense, look up the corresponding file and commit hash directly from the tables below.

## 1. Data Authenticity Statement (Important — Be Explicit)

For academic integrity, simulated data must be clearly labeled. Data in this project fall into three categories:

| Dataset | Nature | Collection Time | Evidence |
|---|---|---|---|
| Cup cooling curve (714 points) | **Real sensor measurement** (DS18B20 immersed in hot water) | 2026-10-23 23:06–23:31 | `docs/report/data/E1_step_response.csv` |
| Probe temp, state machine, buzzer cadence | **Real hardware running** (DS18B20 + state machine + buzzer) | Since 2026-10-23 | Display photos, serial logs |
| Air temp/RH, pressure, illuminance | **Real sensor measurement** (AHT20 + BMP280 + BH1750, 4/4 online) | Since 2026-10-25 | `docs/report/E4-stability.md`, `E6_device_iot_20261104.csv` |
| RC curve family (τ = 30/60/120/180) | **Synthetic** (first-order model + 0.05 °C white noise) | — | `tools/replay_predictor.py` |
| Heating/cooling demo curve | **Synthetic** (`src/sim_source.h`, 24→31.5→24 °C, 5 min period) | — | Used to demonstrate the alert pipeline; tagged `SIM` in code |

**Recommended phrasing for defense**: "Thermal inertia calibration uses real sensor measurements (R² = 0.998). Predictor performance was evaluated on both the real curve and synthetic curves because measuring a real room's τ takes 1–3 hours, so a first-order model was used to cover the parameter range under lab constraints."

## 2. Claim → Evidence

| # | Claim | Evidence | Location |
|---|---|---|---|
| 1 | A first-order thermal inertia model describes real thermal processes | R² = 0.9977, RMSE = 0.314 °C | `docs/report/E1-step-response.md` §4 |
| 2 | Measured time constant τ = 38.9 min | Single-parameter fit (T_inf fixed at 25.28 °C) | `tools/fit_step.py` output |
| 3 | Fitting methodology must be justified (3-parameter fit is ill-conditioned) | Free fit pushes T_inf to the grid upper bound of 35 °C | E1 §3 |
| 4 | Predictor provides early warning on the order of 10 min | Lead time 9.7–13.0 min across 5 scenarios | `docs/report/E2-predictor-replay.md` §2 |
| 5 | Prediction error is conservative ("early" rather than "late") | All 5 scenarios have negative ETA errors (−0.4 to −3.7 min) | E2 §2 |
| 6 | 10 min horizon is a reasonable trade-off | H = 5/10/15/20 sweep; error grows sharply past 10 min | E2 §2 |
| 7 | Initial threshold missed real rooms | τ = 120/180 produced zero warning + analytical bound τ ≤ 60 | E2 §4 Defect 1 |
| 8 | Initial window was only 2 min (despite comments saying 10 min) | 120 samples ÷ 1 s sampling = 2 min | E2 §4 Defect 2 |
| 9 | Cold start produced false warnings within 1 min | Without warmup guard: triggered at 0.9 min with −4.0 min error | E2 §4 Defect 3 |
| 10 | System isolates "air" and "contact/surface" into two separate channels | State machine reads air temp only; 77 °C water on probe no longer triggers room overheat | `src/main.cpp` `air_temp()` / `contact_temp()` |
| 11 | Functional local web dashboard | AP `OverheatNode` → `http://192.168.4.1`, 1 s refresh | `src/webui.h`, `docs/STATUS.md` §10 |
| 12 | Hardware self-test distinguishes "unplugged / swapped / shorted" | Bus level + cross-short check + auto-swap SDA/SCL | `src/main.cpp` `i2c_bus_idle_report()` |
| 13 | Firmware runs 25 min unattended without dropping frames | 1496 s / 751 rows / max row gap 2 s / 0 reboots / 0 reconnects | E4 §2 |
| 14 | Switching data sources must clear the predictor window or stale ETA persists for 6+ min | Observed quiet 23.8 °C room reporting "crossing in 8.2 min" for 189 rows | E4 §3.1 |
| 15 | DS18B20 can hold constant readings in still air; cannot be flagged as stalled prematurely | Held 18.75 °C for several minutes; link 3512/3512 | E4 §3.2 |

## 3. Anticipated Defense Questions

**Q: Isn't your data simulated?**
A: It falls into three categories, documented in Section 1. Thermal inertia calibration uses real sensor measurements (714-row CSV attached for review). When the air channel has no sensor, the UI explicitly displays `no air` and never fabricates readings. Synthetic curves are used solely to cover parameter ranges (room τ = 1–3 h) that cannot be measured within a single evening.

**Q: τ = 38.9 min is for a cup of water; what does that have to do with a room?**
A: Nothing directly, and the report explicitly states it cannot be extrapolated to a room. Its purpose is to prove that a first-order model fits real thermal processes well, validating the linear-extrapolation methodology. Room τ values of 120–180 min are covered via the parameter sweep in E2.

**Q: Why only 10 minutes of lead time—why not earlier?**
A: The horizon sweep (E2 §2) shows error growing to −4.5 / −6.7 min at 15/20 min horizons (trading accuracy for lead time). 10 min is the inflection point with the lowest error ratio and sufficient practical lead time.

**Q: If someone turns on the AC suddenly, will the predictor go haywire?**
A: It clears automatically. The predictor only issues an ETA when the warming slope exceeds the threshold and the window has at least 5 min of span; if the slope turns negative, the warning is immediately revoked. However, this behavior under sudden AC cooling has not been tested experimentally and is listed as a known limitation (E2 §5).

**Q: Why not use machine learning?**
A: We lack long-duration real-room time-series data, and a first-order physical model is interpretable and runs in O(n) on an MCU. Model upgrades can be revisited once sufficient real-world data are collected.

---

## Claims 16–18 (Fail-Safe & Runtime Metrics, Evening of 2026-10-26)

| # | Claim | Evidence | Location |
|---|---|---|---|
| 16 | System enters `FAIL` 30 s after air-channel failure instead of staying silently `NORMAL` | Serial `z` injection → `[fail] air channel 30 s no valid reading -> entering fail-safe`; `l` reports `G=0 R=1/0 mode=FAIL`; `j` reports `"mode":"FAIL","fail":true,"t":null`; pressing `z` again logs `[fail] air channel recovered` | `docs/report/E5-failsafe.md` |
| 17 | Stable memory over 30 min continuous run with no leak signs | Six `[mem]` samples: free heap 242244→241396 B (−848 B/30 min), min watermark 234468, max contiguous block 200692→196596, fragmentation 18→19% | `data/soak_20261026_2112.log` |
| 18 | Updated firmware maintains long-run stability: 0 reboots, 0 serial drops, max row gap 2 s | Soak report: `901 rows / max gap 2 s / reboots 0 / disconnects 0 / time syncs 2 / MARK 14-14` | `data/soak_20261026_2112.log`, `docs/report/E4-stability.md` |

**Counter-example note**: Upon recovery from `FAIL`, the state machine resets to `NORMAL` and re-accumulates the 3 s dwell. If a fault occurs during an actual overheat event, recovery may briefly display `NORMAL` for ~3 s—this is a known trade-off documented in `docs/SAFETY.md` §4.1 and E5 §4.4.

| 19 | Main loop hang triggers automatic watchdog reset | `w` command blocks for 25 s → board resets, boot log line 2 shows `reset=TASK_WDT`; 40 s idle and `x` scan do not reset | `docs/report/E5-failsafe.md` E5b; `docs/SAFETY.md` F14 |

## Claim 20 (Cloud Uplink, 2026-11-04)

| # | Claim | Evidence | Location |
|---|---|---|---|
| 20 | OLED / web UI / cloud share a single source of truth rather than computing separately | Across 16 aligned integer seconds between 34 cloud messages and 88 device CSV rows in the same window: max temp diff 0.0000 °C, RH diff 0.05 %, pressure diff 0.05 hPa | `docs/report/E6-cloud-uplink.md`; `docs/report/data/E6_*.csv`; `docs/report/figures/E6_cloud_uplink.png` |

## Claim 21 (On-Device Non-Blocking 5-Channel Mobile Push, 2026-12-07)

| # | Claim | Evidence | Location |
|---|---|---|---|
| 21 | Overheat / fault alerts push directly from ESP32 to mobile (WeChat / App / Email / SMS / Voice) without blocking sampling or alarms | Dedicated Core 0 FreeRTOS task (12 KB stack) + non-blocking queue; serial `P` triggered all 5 PushPlus channels returning `HTTP 200 · Success` (`wechat/app/mail/sms/voice`), while `loop()` maintained `33→35→37→39→41 s` sampling cadence with zero dropped beats and MQTT stayed online | `src/notify.h`; commits `7601a1f`, `9845c24`, `da461bf`, `5f5980d` |
