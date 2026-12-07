// ============================================================================
//  predictor.h -- Trend estimation for anticipatory warning
//
//  Answers not "how hot is it now", but "how soon will it overheat".
//  The spec (4.2) requires anticipatory behavior -- reactive-only alarms fail.
//
//  Method: 10-minute sliding window + ordinary least-squares linear fit
//          (slope in °C/min), then linear extrapolation to threshold for ETA.
//
//  Limitations (documented here to stay honest):
//    - Linear extrapolation holds only during short-term monotonic warming.
//      Turning on AC or opening windows flips the slope immediately, so a
//      minimum warming slope is enforced; if below it, no ETA is emitted.
//    - 10 min window is a compromise: shorter is noisy, longer lags turns.
//    - Window is trimmed by TIME rather than sample count, because replay
//      testing showed count-based trimming shrinks a 10 min window to 2 min
//      when sample interval changes (2 s capture vs 1 s run), blinding the
//      predictor. See tools/replay_predictor.py experiment logs.
//    - Suppresses predictions for the first 5 min after boot (MIN_SPAN_MIN):
//      without warmup guard, replay triggered a false "ETA 9 min" at minute 1
//      with a 4-min error.
//    - Smoothing is strictly causal (past data only, no future lookahead).
// ============================================================================
#pragma once
#include <Arduino.h>
#include <math.h>

struct Predictor {
  static const int      CAP          = 720;                  // Ring buffer capacity: 1 s * 10 min = 600, with margin
  static const uint32_t WINDOW_MS    = 10UL * 60000UL;       // Effective time window: 10 min
  static const float    MIN_SPAN_MIN;                        // Warmup guard (defined below)
  static const float    MIN_SLOPE;                           // °C/min, calibrated via replay (defined below)

  float    v[CAP];
  uint32_t ts[CAP];
  int      idx = 0;                // Next write index
  int      cnt = 0;                // Valid sample count

  void reset() { idx = 0; cnt = 0; }

  void push(float value, uint32_t now) {
    if (isnan(value)) return;      // Ignore NaN readings so slope isn't corrupted
    v[idx]  = value;
    ts[idx] = now;
    idx = (idx + 1) % CAP;
    if (cnt < CAP) cnt++;
    // Drop samples older than 10 min (decrementing cnt advances the logical head)
    while (cnt > 2 && (uint32_t)(now - ts[(idx - cnt + CAP) % CAP]) > WINDOW_MS) cnt--;
  }

  float latest() const { return cnt ? v[(idx - 1 + CAP) % CAP] : NAN; }

  // Actual span of the window in minutes (< 10 during warmup)
  float span_min() const {
    if (cnt < 2) return 0;
    int first = (idx - cnt + CAP) % CAP;
    int last  = (idx - 1 + CAP) % CAP;
    return (ts[last] - ts[first]) / 60000.0f;
  }

  // Ordinary least-squares slope in °C/min (positive = warming)
  float slope_per_min() const {
    if (cnt < 12 || span_min() < 1.0f) return 0;   // Too little data for a conclusion
    int      first = (idx - cnt + CAP) % CAP;
    uint32_t t0    = ts[first];
    float sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (int i = 0; i < cnt; i++) {
      int   k = (idx - cnt + i + CAP) % CAP;
      float x = (ts[k] - t0) / 60000.0f;
      float y = v[k];
      sx += x; sy += y; sxx += x * x; sxy += x * y;
    }
    float den = (float)cnt * sxx - sx * sx;
    if (fabsf(den) < 1e-6f) return 0;
    return ((float)cnt * sxy - sx * sy) / den;
  }

  // Minutes until crossing target at current slope; returns NAN if not predictable
  float minutes_to(float target, float min_slope = MIN_SLOPE,
                   float min_span = MIN_SPAN_MIN) const {
    if (span_min() < min_span) return NAN;   // Window not yet full; slope unreliable
    float s   = slope_per_min();
    float now = latest();
    if (isnan(now))    return NAN;
    if (s < min_slope) return NAN;      // Flat or cooling; no meaningful ETA
    if (now >= target) return 0.0f;
    return (target - now) / s;
  }
};

// Out-of-class definition for non-integral static members (Arduino gnu++11 forbids in-class float init)
const float Predictor::MIN_SPAN_MIN = 5.0f;
const float Predictor::MIN_SLOPE    = 0.02f;
