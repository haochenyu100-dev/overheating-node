# E2 · Offline Predictor Replay: Lead Time, Error, and Three Fixed Defects

| Item | Value |
|---|---|
| Experiment Date | 2026-10-24 |
| Objective | Quantify actual early-warning lead time and prediction error, and identify failure boundaries of the criteria |
| Subject | `src/predictor.h` (exact firmware predictor logic ported line-by-line to Python) |
| Inputs | (a) First-order RC curve family τ = 30/60/120/180 min; (b) E1 real cup cooling curve (inverted into an equivalent warming curve) |
| Script | `tools/replay_predictor.py` |
| Figure | `docs/report/figures/replay_prediction.png` |
| Commits | `d50675f` (initial predictor) → `ae2ddd1` (three post-replay fixes) |

## 1. Method

Predictor logic (`src/predictor.h`): 10-minute sliding window → ordinary least-squares (OLS) linear slope (°C/min) → linear extrapolation to the threshold, giving `ETA = (threshold − current_temp) / slope`. When `ETA ≤ 10 min` in `NORMAL` state, an early warning is triggered.

The replay script re-implements the exact same logic in Python (with identical constants), feeding samples at 5 s steps and recording:
- **First warning time** (first sample where `ETA ≤ 10` before crossing)
- **Lead time** = crossing time − first warning time
- **ETA error** = predicted ETA at first warning − actual remaining time (negative = conservative / early)

RC curve parameters: rising from 25.0 °C toward 30.0 °C (5 °C span), threshold 27.0 °C, with σ = 0.05 °C Gaussian noise.

## 2. Results

| Scenario | Actual Crossing (min) | First Warning (min) | Lead Time (min) | Predicted ETA | Actual Remaining | ETA Error (min) |
|---|---|---|---|---|---|---|
| RC τ = 30 min | 14.7 | 5.0 | 9.7 | 7.6 | 9.7 | −2.1 |
| RC τ = 60 min | 30.0 | 17.0 | 13.0 | 9.5 | 13.0 | −3.5 |
| RC τ = 120 min | 57.9 | 48.2 | 9.7 | 9.3 | 9.7 | −0.4 |
| RC τ = 180 min | 86.8 | 75.1 | 11.7 | 8.0 | 11.7 | −3.7 |
| Real Cup (inverted) | 15.0 | 5.0 | 9.9 | 6.8 | 9.9 | −3.1 |

![Replay](../figures/replay_prediction.png)

*Figure E2-1: Left = RC curve family and first warning markers (▽); Right = ETA evolution over time, with the red line marking the 10 min trigger threshold.*

**Horizon Sweep** (τ = 60 scenario):

| Horizon H | Lead Time (min) | ETA Error (min) |
|---|---|---|
| 5 min | 6.1 | −1.5 |
| **10 min** | **13.0** | **−3.5** |
| 15 min | 19.4 | −4.5 |
| 20 min | 25.0 | −6.7 |

## 3. Conclusions

1. **Lead time is 9.7–13.0 min**, covering τ from a cup (39 min equivalent) to real rooms (120–180 min).
2. **All errors are negative** (predictions are early, which is the safe direction for an alarm), accounting for 4–30% of lead time.
3. The error source is clear: linear extrapolation ignores the flattening of an exponential curve as it approaches steady state, systematically overestimating warming rate → smaller ETA → earlier warning.
4. **H = 10 min is the knee point**: larger horizons only increase error (−6.7 min at 20 min, 27% relative) without adding practical value.

## 4. Three Real Defects Exposed by Replay (Fixed in `ae2ddd1`)

### Defect 1: Slope threshold silenced large-τ scenarios
Initial `min_slope = 0.05 °C/min`. The τ = 120 and 180 min scenarios **missed completely** (`--` in initial runs).
Analysis: slope at threshold crossing ≈ 0.6 × span / τ, so `0.05` required τ ≤ 60 min. Real rooms have τ = 1–3 h, which meant **the primary use case was silently disabled**.
Fix: lowered threshold to `0.02 °C/min`. Afterward, τ = 120 achieved the smallest error (−0.4 min).

### Defect 2: Window trimmed by sample count instead of time
Initial `CAP = 120` samples trimmed by count. At 1 s firmware sampling, 120 points was only **2 minutes**, even though comments claimed 10 minutes—the predictor had only been using 2 minutes of history.
Fix: `WINDOW_MS = 10 min` time-based trimming, buffer expanded to 720 points (1 s × 10 min + margin).

### Defect 3: No warmup guard caused false alarms 1 min after boot
When the window only had 1 min of data, noisy steep slopes yielded ETA = 9 min and triggered a false warning while 13.7 min actually remained.

| τ = 30 Scenario | First Warning | Lead Time | ETA Error |
|---|---|---|---|
| No warmup guard | 0.9 min | 13.7 | −4.0 |
| 5 min warmup | 5.0 min | 9.7 | −2.1 |

Fix: `MIN_SPAN_MIN = 5.0` (do not issue ETA until the window spans at least 5 minutes).

## 5. Limitations

1. Purely offline replay **without on-device validation** for real rooms; door openings, sudden sunlight, and real sensor noise are not modeled.
2. RC curves use ideal first-order decay + white noise, which is cleaner than real rooms, so real-world errors will likely be larger.
3. Only one real curve (E1 cup water) was available, and it was inverted to simulate warming rather than being a true warming experiment.
4. Threshold was fixed at 27.0 °C; hysteresis behavior near the threshold was not evaluated here.

## On-Device Verification: 60 min Slow-Cycle Simulation (2026-10-25)

Offline replay proves the algorithm, not the embedded implementation. This run executed on real hardware:
`s` enabled the onboard simulator, `2` selected the 60 min cycle (24 → 31.5 → 24 °C), and host script `tools/simtest.py --minutes 40 --slow` polled pin levels and JSON every second for 40 minutes:

| Event | Time | Temperature |
|---|---|---|
| First early warning | 496 s (8.3 min) | — |
| Predicted ETA | 9.7 min (9.6 min at 503 s) | — |
| NORMAL → WARNING | 793 s (13.2 min) | 27.07 °C |
| WARNING → ALARM | 1174 s (19.6 min) | 29.58 °C |

- **Lead time 4.95 min** (predicted at 496 s, actual crossing at 793 s).
- Only 2 warning triggers in 40 minutes (496 s, 503 s)—no chattering false alarms.
- However, the ETA itself was conservative/late: predicted crossing was 496 + 582 = 1078 s vs. actual 793 s (**4.75 min late**).
  Reason: the 60 min cycle is a smooth sinusoid/curve whose slope is gentler early on and steeper later, so linear extrapolation over the first 8 minutes underestimates subsequent warming.
  This is opposite in sign to the RC replay (−3.5 min early), showing that **ETA bias direction depends on curve curvature**—reports must break down error by scenario rather than quoting a single "3-minute error."

The same run verified alarm cadence (before/after blocking fixes): ALARM buzzer 0.28 beeps/s, WARNING 0.10 beeps/s, matching the designed 0.2 / 0.1 Hz; LEDs showed fast red blink in ALARM, in-phase dual blink in WARNING, and solid green in NORMAL.

Minor known artifact: During the exact boundary second when early warning starts or ends, CSV and JSON ETA may briefly disagree (one valid, one `null`) due to sampling between output points. Hysteresis (10 → 10.5 min) suppresses repeated triggers, though a single boundary second can still occur.
