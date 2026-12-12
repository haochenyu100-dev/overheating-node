// ============================================================================
//  sim_source.h -- Simulated data source
//
//  Used to exercise upper-layer logic (metrics, state machine, OLED, alerts)
//  before hardware arrives. Key constraint: simulated data must flow through
//  the exact same pipeline as real sensors, otherwise you only test the mock.
//
//  Curve design (modeled like an unconditioned south-facing room):
//    5-minute period, temp 24 -> 31.5 -> 24 °C, RH inverse 62 -> 36 %,
//    allowing a full NORMAL -> WARNING -> ALARM -> recovery cycle in minutes.
// ============================================================================
#pragma once
#include <Arduino.h>
#include <math.h>

struct SimSource {
  float t   = 24.0f;
  float rh  = 60.0f;
  float lux = 100.0f;
  uint32_t period_ms = 300000;   // 5-min full heating/cooling cycle
  uint32_t start_ms  = 0;        // Phase anchor so every SIM run starts smoothly at 24.0 C

  void reset(uint32_t now) { start_ms = now; }

  void update(uint32_t now) {
    float ph    = (float)((now - start_ms) % period_ms) / (float)period_ms;   // 0..1 from toggle time
    float drive = 0.5f - 0.5f * cosf(ph * 2.0f * PI);            // Smooth 0..1..0

    t   = 24.0f + 7.5f * drive;
    rh  = 62.0f - 26.0f * drive;
    lux = 50.0f + 900.0f * drive;

    // Add slight noise so the curve isn't unrealistically clean and filtering is visible
    t  += (random(-100, 101) / 100.0f) * 0.08f;
    rh += (random(-100, 101) / 100.0f) * 0.6f;
  }
};
