#pragma once

// ---------------------------------------------------------------------------
// Actuator layer
//
// Purpose: turn "heat detected" into "take action". Four slots correspond to
// the four most common household actuators:
//   fan   Fan           -- cheapest and most effective; runs first when warm
//   ac    AC            -- auto-enabled only in ALARM (high power, frequent
//                          cycling wears out the compressor)
//   dehum Dehumidifier  -- enabled on high dew point (stuffy), more effective
//                          than simply lowering temperature
//   relay Spare relay   -- reserved for lights, exhaust fan, window blinds, etc.
//
// Three hard rules (to prevent foot-guns):
//  1) All slots default to OFF at boot, with wired=false. When no actuator is
//     connected, the UI must show "reserved / unwired", never a fake active AC.
//  2) During ALARM, manually turning fan/ac from AUTO to OFF is blocked --
//     the worst thing during an alarm is accidentally turning off the fan.
//     Turning it off requires explicit confirmation (confirm=true).
//  3) AUTO turn-off includes a 5-min hold to avoid rapid cycling near thresholds.
//
// Pins: all general-purpose GPIOs, avoiding G4/G5 (I2C), G6 (1-Wire),
// G7 (buzzer), G15/G16 (LEDs), G17 (button), 33-37 (PSRAM), 19/20 (USB),
// and 0/45/46 (strapping).
// ---------------------------------------------------------------------------

#include <Arduino.h>

#define ACT_COUNT 4
#define ACT_HOLD_MS 300000UL   // 5-min off-delay hold

enum ActMode { ACT_OFF = 0, ACT_AUTO = 1, ACT_ON = 2 };

struct ActSlot {
  const char* id;      // Short ID for JSON / Web UI
  const char* name;    // Display name for serial and Web UI
  int pin;             // Reserved output GPIO pin
  ActMode mode;        // User intent: OFF / AUTO / forced ON
  bool state;          // Actual output level (true = ON)
  bool wired;          // Whether an actuator is physically wired to this slot
  uint32_t hold_until; // AUTO off-delay hold deadline
  const char* why;     // Reason for last state change (for serial debugging)
};

static ActSlot g_act[ACT_COUNT] = {
    {"fan",   "Fan",          18, ACT_OFF, false, false, 0, "OFF by default at boot"},
    {"ac",    "AC",           21, ACT_OFF, false, false, 0, "OFF by default at boot"},
    {"dehum", "Dehumidifier",  3, ACT_OFF, false, false, 0, "OFF by default at boot"},
    {"relay", "Spare Relay",  10, ACT_OFF, false, false, 0, "OFF by default at boot"},
};

static uint32_t g_act_last_req = 0;   // Timestamp of last manual operation (for Web UI)
static uint32_t g_act_req_count = 0;  // Total manual operation count

static const char* act_mode_str(ActMode m) {
  switch (m) {
    case ACT_OFF:  return "OFF";
    case ACT_AUTO: return "AUTO";
    case ACT_ON:   return "ON";
  }
  return "?";
}

static void act_begin() {
  for (int i = 0; i < ACT_COUNT; i++) {
    pinMode(g_act[i].pin, OUTPUT);
    digitalWrite(g_act[i].pin, LOW);
    g_act[i].state = false;
  }
  Serial.println("[act] Actuator layer ready: all 4 slots OFF, unwired (UI shows \"Reserved\")");
}

// Drive the actual pin: when wired=false, only record state without toggling GPIO (avoids floating/driving unwired pins)
static void act_apply(int i, bool on, const char* why) {
  ActSlot& s = g_act[i];
  if (s.state != on) {
    s.state = on;
    s.why = why;
    Serial.printf("[act] %s -> %s (%s)\n", s.name, on ? "ON" : "OFF", why);
  }
  if (s.wired) digitalWrite(s.pin, on ? HIGH : LOW);
}

// Called once per second: determine AUTO slot outputs from state machine / dew point / heating slope
static void act_service(uint32_t now, int mode, float dew_c, float slope_c_per_min) {
  // ---- Fan: starts on WARNING, holds 5 min after exiting ----
  {
    ActSlot& s = g_act[0];
    if (s.mode == ACT_AUTO) {
      bool want = (mode == 2 /*ALARM*/) || (mode == 1 /*WARNING*/);
      if (want) {
        s.hold_until = now + ACT_HOLD_MS;
        act_apply(0, true, mode == 2 ? "ALARM interlock" : "WARNING interlock");
      } else if ((int32_t)(s.hold_until - now) > 0) {
        act_apply(0, true, "Off-delay hold");
      } else {
        act_apply(0, false, "Returned to normal");
      }
    } else if (s.mode == ACT_ON) {
      act_apply(0, true, "Manual forced ON");
    } else {
      act_apply(0, false, "Manual OFF");
    }
  }

  // ---- AC: auto-enabled only in ALARM (high power, excluded from WARNING) ----
  {
    ActSlot& s = g_act[1];
    if (s.mode == ACT_AUTO) {
      bool want = (mode == 2);
      if (want) {
        s.hold_until = now + ACT_HOLD_MS;
        act_apply(1, true, "ALARM interlock");
      } else if ((int32_t)(s.hold_until - now) > 0) {
        act_apply(1, true, "Off-delay hold");
      } else {
        act_apply(1, false, "Returned to normal");
      }
    } else if (s.mode == ACT_ON) {
      act_apply(1, true, "Manual forced ON");
    } else {
      act_apply(1, false, "Manual OFF");
    }
  }

  // ---- Dehumidifier: ON when dew point >= 20 C and still rising; ignores temperature ----
  {
    ActSlot& s = g_act[2];
    if (s.mode == ACT_AUTO) {
      bool stuffy = (!isnan(dew_c)) && (dew_c >= 20.0f);
      bool rising = (!isnan(slope_c_per_min)) ? (slope_c_per_min > 0.02f) : false;
      bool want = stuffy && rising;
      if (want) {
        s.hold_until = now + ACT_HOLD_MS;
        act_apply(2, true, "Stuffy-air interlock");
      } else if ((int32_t)(s.hold_until - now) > 0) {
        act_apply(2, true, "Off-delay hold");
      } else {
        act_apply(2, false, stuffy ? "Dew point high but no longer rising" : "Air not stuffy");
      }
    } else if (s.mode == ACT_ON) {
      act_apply(2, true, "Manual forced ON");
    } else {
      act_apply(2, false, "Manual OFF");
    }
  }

  // ---- Spare relay: no automatic logic, reserved for user-defined loads ----
  {
    ActSlot& s = g_act[3];
    if (s.mode == ACT_AUTO) {
      act_apply(3, false, "Spare slot has no auto action in AUTO");
    } else if (s.mode == ACT_ON) {
      act_apply(3, true, "Manual forced ON");
    } else {
      act_apply(3, false, "Manual OFF");
    }
  }
}

// Set mode. Returns 0 on success; 1 on invalid index; 2 if blocked by interlock (requires confirm=true).
// Current alarm mode is provided by g_mode_int() in main.cpp to avoid tight coupling with the main state machine.
extern int g_mode_int();

static int act_set_mode(int idx, ActMode m, bool confirm) {
  if (idx < 0 || idx >= ACT_COUNT) return 1;
  ActSlot& s = g_act[idx];
  // Interlock: forbid turning off fan/ac during ALARM/WARNING (whether from AUTO or ON --
  // previously only checked AUTO, allowing AUTO->ON->OFF in two steps to bypass the interlock;
  // WARNING is included too since the room is already >=27 °C and turning off the fan is counterproductive)
  if (m == ACT_OFF && (idx == 0 || idx == 1) && !confirm) {
    int mode = g_mode_int();           // 1 = WARNING, 2 = ALARM
    if (mode >= 1) {
      Serial.printf("[act] Rejected: cannot turn off %s during %s (confirmation required)\n",
                    mode == 2 ? "ALARM" : "WARNING", s.name);
      return 2;
    }
  }
  s.mode = m;
  g_act_last_req = millis();
  g_act_req_count++;
  Serial.printf("[act] Manual set %s -> %s\n", s.name, act_mode_str(m));
  return 0;
}

// Compact JSON: [{"i":0,"s":1,"m":1,"e":0},...]  i=index s=actual state m=mode e=wired
static void act_json(char* b, size_t n) {
  size_t used = 0;
  used += snprintf(b + used, n - used, "[");
  for (int i = 0; i < ACT_COUNT && used < n; i++) {
    used += snprintf(b + used, n - used, "%s{\"i\":%d,\"s\":%d,\"m\":%d,\"e\":%d}",
                     i ? "," : "", i, g_act[i].state ? 1 : 0,
                     (int)g_act[i].mode, g_act[i].wired ? 1 : 0);
  }
  snprintf(b + used, n - used, "]");
}

// Serial table: printed by 'a' command
static void act_report() {
  Serial.println("---- Actuator Layer ----");
  for (int i = 0; i < ACT_COUNT; i++) {
    Serial.printf("  [%d] %-12s mode=%-4s out=%-3s pin=G%-2d wired=%s  reason=%s\n",
                  i, g_act[i].name, act_mode_str(g_act[i].mode),
                  g_act[i].state ? "ON" : "OFF", g_act[i].pin,
                  g_act[i].wired ? "Wired" : "Reserved", g_act[i].why);
  }
  Serial.printf("  Manual ops: %lu, last: %lu s ago\n",
                (unsigned long)g_act_req_count,
                (unsigned long)(g_act_req_count ? (millis() - g_act_last_req) / 1000UL : 0));
  Serial.println("  Cmds: F/C/H/R cycle Fan/AC/Dehum/Relay OFF->AUTO->ON; w toggles simulated wired state");
}

// Simulated wiring toggle: used without relays to demonstrate real pin level changes once wired
static void act_toggle_wired() {
  bool now = !g_act[0].wired;
  for (int i = 0; i < ACT_COUNT; i++) g_act[i].wired = now;
  Serial.printf("[act] Actuator wiring state -> %s (GPIO levels now actively driven)\n",
                now ? "Wired (sim)" : "Reserved");
  for (int i = 0; i < ACT_COUNT; i++) digitalWrite(g_act[i].pin, g_act[i].state ? HIGH : LOW);
}

static void act_cycle(int idx) {
  ActMode next = (ActMode)(((int)g_act[idx].mode + 1) % 3);
  int r = act_set_mode(idx, next, false);
  if (r == 2) {
    Serial.println("[act] Blocked by interlock (WARNING/ALARM); use Web UI to confirm turn-off");
    return;
  }
  Serial.printf("[act] %s -> %s\n", g_act[idx].name, act_mode_str(next));
}
