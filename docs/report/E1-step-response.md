# E1 · Hot-Water Step Response: First-Order Thermal Inertia Calibration

| Item | Value |
|---|---|
| Experiment Date | 2026-10-23 23:06:46 – 23:30:52 (UTC+8) |
| Objective | Validate the premise that indoor thermal processes can be modeled by a first-order linear system and measure the order of magnitude of the time constant τ |
| Test Object | Mug of hot water (~250 mL), natural cooling, still air, unstirred |
| Sensor | DS18B20 waterproof probe (0.5 m cable, immersed in water), 0.0625 °C resolution |
| MCU | ESP32-S3 N16R8, Arduino framework, serial CSV output, 2 s sampling period |
| Ambient | Room temp measured by probe prior to immersion: 25.28 °C (used as T_inf) |
| Raw Data | `docs/report/data/E1_step_response.csv` (714 rows, tracked copy in repo) |
| Scripts | `tools/capture_step.py` → `tools/fit_step.py` → `tools/plot_step.py` |
| Commit | `91109e8 feat(calib): hot-water step response + first-order fit tau=38.9min (R2=0.998)` |

## 1. Motivation

The core feature of this project is predicting how long until an overheat threshold is crossed. Any prediction must first answer: **how does temperature respond to a thermal disturbance?**

If a room behaves as a first-order inertial system, its temperature response to a heat source is monotonic and extrapolatable, making 10-minute linear extrapolation reasonable.
If it is high-order or strongly delayed, 10-minute linear extrapolation lacks physical basis. Thus, this experiment establishes the methodological premise for the predictor rather than padding data.

A mug of water was chosen instead of a room because a mug completes a **full cooling curve within 25 minutes**, whereas a room has τ = 1–3 hours and cannot be measured in a single evening.
The mug demonstrates **how well a first-order model fits a real thermal object**, not the room's own τ.

## 2. Reproducible Procedure

```bash
# 1) Flash current firmware (serial prints one CSV row per second: t_s,T,RH,LUX,EXT,WBGT,HI,SL,ETA,MODE)
pio run -t upload

# 2) Start capturing for 25 minutes
python tools/capture_step.py --port COM7 --minutes 25
#    -> data/step_response_<YYYYmmdd_HHMM>.csv

# 3) ~1 minute after capture starts, immerse the probe in hot water (step input) and keep still
# 4) Mute the buzzer when the alarm triggers (appends to the same CSV without interrupting capture)
python tools/mute_and_capture.py --port COM7

# 5) Fit & plot
python tools/fit_step.py
python tools/plot_step.py
```

## 3. Data Processing

Model: `T(t) = T_inf + (T0 - T_inf) · exp(-t/τ)`

Fitting strategy (a pitfall worth noting in the report):
- **Free 3-parameter fitting is ill-conditioned**. Allowing T_inf, T0, and τ to vary freely drives T_inf to the grid upper bound of 35 °C ("trading a higher ambient temperature for a longer τ"). The two parameters cancel out, yielding a physically meaningless fit (τ = 29.1 min, T_inf = 35.0 °C). Because the capture spans only 0.6τ, the data cannot independently constrain both T_inf and τ.
- **Switched to single-parameter fitting**: T_inf is fixed at the pre-immersion room temperature of 25.28 °C, fitting only τ (with T0 given in closed form by the curve). This matches the degrees of freedom supported by the dataset.

## 4. Results

| Quantity | Value |
|---|---|
| Peak Temperature | 77.50 °C (~1 min after immersion) |
| Initial Temperature T0 | 76.47 °C |
| Ambient Temperature T_inf | 25.28 °C (fixed) |
| **Time Constant τ** | **2334.8 s = 38.91 min** |
| Goodness of Fit R² | **0.9977** |
| Root Mean Square Error (RMSE) | **0.314 °C** |
| Half-Life of ΔT | 27.0 min |
| 90% Heat Transfer Complete | 90 min |

![First-Order Fit](../figures/step_response_fit.png)

*Figure E1-1: Red line = DS18B20 measurement; black dashed line = first-order model (τ = 38.9 min); gray dashed line = ambient 25.28 °C.*

## 5. Conclusions

1. The first-order model fits the real thermal process closely (R² = 0.998, residual 0.31 °C—near the DS18B20 resolution and noise floor), **validating the short-horizon linear extrapolation premise**.
2. The magnitude of τ sets the prediction horizon: at τ = 39 min, 10 minutes spans only 0.26τ, keeping linear extrapolation error bounded (observed −2 to −4 min in E2).
3. The mug's τ = 39 min **cannot** be used directly as a room's τ. Typical rooms have τ = 1–3 h, which is why E2 sweeps τ = 120/180 min.

## 6. Limitations (Must Be Included in Report)

1. **Not strictly single-exponential**: Effective τ is ~25 min early on and ~44 min later, because evaporative heat loss decreases nonlinearly as water cools, combined with the probe's own thermal response time. Thus τ = 38.9 min is an effective value for this temperature range, not a constant material property.
2. **Captured only 0.6τ**: T_inf and τ are coupled; fixing T_inf makes the confidence interval on τ wider than R² alone suggests.
3. **Single point, single run, no replicates**: No repeat trials across different water volumes or ambient temperatures; repeatability is unverified.
4. **Immersion vs. air measurement**: Thermal contact in water differs from measuring indoor air (where the probe's protective sheath dominates response time, typically shorter).
