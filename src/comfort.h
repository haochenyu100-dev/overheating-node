// ============================================================================
//  comfort.h -- Translate raw numbers into a human-usable comfort sensation
//
//  Why dew point is the primary metric instead of relative humidity:
//    RH varies with temperature -- in the same room, 22 C/60% in the morning
//    and 28 C/60% at noon feel completely different despite identical RH.
//    Dew point represents actual moisture content independent of temperature,
//    and is the ASHRAE 55 standard for mugginess: 16.7 C is the comfort upper
//    limit, >20 C feels sticky, and >24 C feels oppressively muggy.
//
//  Temperature thresholds (27 / 29.5) align with the state machine thresholds
//  to avoid contradictions like "displays WARM without triggering a warning".
//  Pressure is advisory only (< 1000 hPa often precedes muggy/stormy weather).
//  Illuminance is advisory only (strong light adds radiant heat, but without
//  an indoor radiation model we do not overstate it as a metric).
// ============================================================================
#pragma once
#include <math.h>

enum ComfortLevel {
  CF_UNKNOWN = 0,
  CF_COOL,          // Cool
  CF_DRY,           // Dry
  CF_FRESH,         // Fresh / Comfortable
  CF_HUMID,         // Humid
  CF_STUFFY,        // Stuffy
  CF_OPPRESSIVE,    // Oppressive
  CF_WARM,          // Warm
  CF_HOT            // Hot
};

struct Comfort {
  ComfortLevel level;
  const char*  ascii;   // For OLED display (U8g2 font is ASCII-only)
  const char*  zh;      // For Web UI / reports
};

// Dew-point classification (common ASHRAE 55 bands)
//   < 10 C Dry | 10-16 Fresh | 16-20 Humid | 20-24 Stuffy | > 24 Oppressive
static Comfort comfort_of(float t_c, float dew_c) {
  if (isnan(t_c) || isnan(dew_c)) return {CF_UNKNOWN, "NO DATA", "No Data"};
  if (t_c < 18.0f)        return {CF_COOL,       "COOL",   "Cool"};
  if (t_c >= 29.5f)       return {CF_HOT,        "HOT",    "Hot"};
  if (t_c >= 27.0f)       return {CF_WARM,       "WARM",   "Warm"};
  if (dew_c >= 24.0f)     return {CF_OPPRESSIVE, "SAGGY",  "Oppressive"};
  if (dew_c >= 20.0f)     return {CF_STUFFY,     "STUFFY", "Muggy"};
  if (dew_c >= 16.0f)     return {CF_HUMID,      "HUMID",  "Humid"};
  if (dew_c >= 10.0f)     return {CF_FRESH,      "FRESH",  "Fresh"};
  return {CF_DRY, "DRY", "Dry"};
}
