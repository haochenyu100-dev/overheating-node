// ============================================================================
//  metrics.h -- Thermal stress metrics (pure functions, hardware-free, testable)
//
//  Why these are needed:
//    Dry-bulb temperature only says "how hot the air is". At 30 °C, 40% vs 85%
//    RH imposes vastly different strain on the body. Section 4.2 requires more
//    than a single temperature reference, so temp and RH are combined into
//    standard indices used by the state machine and predictor.
// ============================================================================
#pragma once
#include <math.h>

// Fahrenheit <-> Celsius
static inline float c2f(float c) { return c * 9.0f / 5.0f + 32.0f; }
static inline float f2c(float f) { return (f - 32.0f) * 5.0f / 9.0f; }

// ---------------------------------------------------------------------------
//  Heat Index (Rothfusz regression, used by NWS)
//
//  Inputs: dry-bulb temp t_c (°C), relative humidity rh (%)
//  Output: apparent temperature (°C)
//
//  Low-temp note: full Rothfusz distorts below 26.7 °C; NWS convention uses the
//  simplified Steadman formula there, which we follow.
// ---------------------------------------------------------------------------
static inline float heat_index_c(float t_c, float rh) {
  if (isnan(t_c) || isnan(rh)) return NAN;

  float t  = c2f(t_c);
  float hi = -42.379f
           + 2.04901523f * t
           + 10.14333127f * rh
           - 0.22475541f * t * rh
           - 0.00683783f * t * t
           - 0.05481717f * rh * rh
           + 0.00122874f * t * t * rh
           + 0.00085282f * t * rh * rh
           - 0.00000199f * t * t * rh * rh;

  if (t < 80.0f) {                       // Use Steadman simplified formula below 26.7 °C
    hi = 0.5f * (t + 61.0f + (t - 68.0f) * 1.2f + rh * 0.094f);
  }
  return f2c(hi);
}

// ---------------------------------------------------------------------------
//  Natural Wet-Bulb Temperature Tnwb (Stull 2011 empirical formula)
//  Valid at 1 atm without strong radiation; used here for indoor conditions.
// ---------------------------------------------------------------------------
static inline float wet_bulb_c(float t_c, float rh) {
  if (isnan(t_c) || isnan(rh)) return NAN;
  if (rh <= 0.0f) return NAN;

  float tw = t_c * atanf(0.151977f * sqrtf(rh + 8.313659f))
           + atanf(t_c + rh)
           - atanf(rh - 1.676331f)
           + 0.00391838f * powf(rh, 1.5f) * atanf(0.023101f * rh)
           - 4.686035f;
  return tw;
}

// ---------------------------------------------------------------------------
//  Indoor WBGT (ISO 7243, no solar radiation)
//
//  Standard: WBGT = 0.7 * Tnwb + 0.3 * Tg
//  Without a black-globe thermometer (Tg), dry-bulb T approximates Tg indoors
//  with no direct sunlight. Note in report: outdoor sun requires a real globe.
// ---------------------------------------------------------------------------
static inline float wbgt_indoor_c(float t_c, float rh) {
  float tnwb = wet_bulb_c(t_c, rh);
  if (isnan(tnwb)) return NAN;
  return 0.7f * tnwb + 0.3f * t_c;
}

// ---------------------------------------------------------------------------
//  Dew Point (Magnus formula)
//  Purpose: quantify mugginess -- >20 °C feels humid/uncomfortable, >24 °C oppressive.
// ---------------------------------------------------------------------------
static inline float dew_point_c(float t_c, float rh) {
  if (isnan(t_c) || isnan(rh) || rh <= 0.0f) return NAN;
  const float a = 17.27f, b = 237.7f;
  float g = a * t_c / (b + t_c) + logf(rh / 100.0f);
  return b * g / (a - g);
}
