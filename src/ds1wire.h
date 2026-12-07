// Low-level 1-Wire bit-banging -- for DIAGNOSTICS only, NOT for temperature reads.
//
// -- Role of this file (after 2026-10-26) --
// Temperature reads now use the OneWire library (see src/ds18b20.h). Reason: this
// manual implementation detects the presence pulse on reset, but byte reads are
// always garbled -- across sample points 4/6/8/10/12/15/20/25 us and slots
// 70/100/130 us, READ ROM CRC never passed (typical output `B0 E7 00 60 FF FF FF FF`),
// while the OneWire library on the same wire immediately read `28 4F 3D DC 00 00 00 34`
// (CRC OK). Hardware was fine; manual edge/release timing was imprecise.
//
// Why keep it? For protocol-free bare-bus inspection during troubleshooting:
//   * ow_reset()            -- check if any device responds (~1 ms, 400x faster than temp read)
//   * ow_presence_profile() -- measure presence pulse start/width to distinguish real device vs wire capacitance
//   * ow_probe_dump()       -- dump raw READ ROM / Read Scratchpad bytes
//   * ow_read_rom_ex()      -- custom slot/sample timing to probe timing tolerance
//   * ow_presence()         -- fast presence check for pin scanning
// These only need coarse tens-of-microseconds checks, not byte-level accuracy.
//
// -- Bit timing conventions --
// ESP32 internal pull-up (~45k) with 0.5 m jumper wire (100-400 pF) gives tau up to 18 us, so:
//   * Call ow_recharge() before each read slot to actively drive the bus high and charge wire capacitance;
//   * Default sample point is 12 us (tunable via g_ow_sample_us); spec requires sampling within 15 us;
//   * Write 0 holds low 60 us; write 1 pulls low 3 us then immediately drives high.
// Single device on bus, so SKIP ROM (0xCC) is used everywhere to avoid fragile ROM search on weak pull-up.

#pragma once
#include <Arduino.h>

static const uint8_t OW_CMD_SKIP_ROM = 0xCC;
static const uint8_t OW_CMD_READ_SCRATCH = 0xBE;
static const uint8_t OW_CMD_READ_ROM = 0x33;

static uint8_t ow_crc8(const uint8_t *data, uint8_t len) {
  uint8_t crc = 0;
  while (len--) {
    uint8_t in = *data++;
    for (uint8_t i = 0; i < 8; i++) {
      uint8_t mix = (crc ^ in) & 0x01;
      crc >>= 1;
      if (mix) crc ^= 0x8C;
      in >>= 1;
    }
  }
  return crc;
}

// Bus reset. Returns true if a device pulls down a presence pulse.
static bool ow_reset(int pin) {
  pinMode(pin, OUTPUT);
  digitalWrite(pin, LOW);
  delayMicroseconds(500);          // Spec requires >=480us
  pinMode(pin, INPUT_PULLUP);      // Release, let internal pull-up pull high
  delayMicroseconds(70);           // Presence pulse starts at 15-60us, lasts 60-240us
  bool presence = (digitalRead(pin) == LOW);
  delayMicroseconds(430);          // Wait for presence pulse to end (~500us total)
  pinMode(pin, INPUT_PULLUP);
  return presence;
}

static void ow_recharge(int pin, uint16_t us) {
  // Actively drive bus high to charge wire capacitance. During write slots the
  // device only listens and never drives the bus, so driving high won't contend;
  // without this, after a 60us write-0 the 45k pull-up takes tens of us to rise,
  // causing the device to see the next slot as continuously low.
  pinMode(pin, OUTPUT);
  digitalWrite(pin, HIGH);
  delayMicroseconds(us);
}

static void ow_write_bit(int pin, bool bit) {
  pinMode(pin, OUTPUT);
  digitalWrite(pin, LOW);          // Slot start: pull low >=1us
  delayMicroseconds(3);
  if (bit) {
    digitalWrite(pin, HIGH);       // Device samples at 15us, must be high here
    delayMicroseconds(62);         // Total slot ~65us
  } else {
    delayMicroseconds(57);         // Write 0: hold low 60us
    digitalWrite(pin, HIGH);
    delayMicroseconds(20);         // Recharge for a clean high level on next slot
  }
  pinMode(pin, INPUT_PULLUP);
}

static uint16_t g_ow_sample_us = 12;   // Read-slot sample point (us), tunable

static bool ow_read_bit(int pin) {
  ow_recharge(pin, 20);            // Ensure line is fully high first
  pinMode(pin, OUTPUT);
  digitalWrite(pin, LOW);
  delayMicroseconds(3);            // Initial low pulse
  pinMode(pin, INPUT_PULLUP);
  // DS18B20 spec: host must sample within 15us of falling edge; device holds 0
  // for only ~15-30us. Sampling at 42us reads all real 0s as 1s (entire byte FF),
  // which is why temp reads failed; presence pulse was readable because it lasts 60-240us.
  delayMicroseconds(g_ow_sample_us);
  bool v = digitalRead(pin);
  delayMicroseconds(60 - 3 - g_ow_sample_us > 45 ? 45 : 45);   // Pad to ~60us slot
  return v;
}

static void ow_write_byte(int pin, uint8_t b) {
  for (uint8_t i = 0; i < 8; i++) {
    ow_write_bit(pin, (b >> i) & 0x01);   // LSB first
  }
}

static uint8_t ow_read_byte(int pin) {
  uint8_t b = 0;
  for (uint8_t i = 0; i < 8; i++) {
    if (ow_read_bit(pin)) b |= (uint8_t)(1 << i);
  }
  return b;
}

// Read ROM code (single device allows READ ROM without search). Returns true on CRC OK.
static bool ow_read_rom(int pin, uint8_t rom[8]) {
  if (!ow_reset(pin)) return false;
  ow_write_byte(pin, OW_CMD_READ_ROM);
  for (int i = 0; i < 8; i++) rom[i] = ow_read_byte(pin);
  return ow_crc8(rom, 7) == rom[7];
}

// Diagnostic: measure how long the bus stays low after reset (us).
// Real device: pulls low after 15-60us, holds 60-240us -> >100us total.
// Pure capacitance: rises back high within a few us after release.
static void ow_presence_profile(int pin, const char *tag) {
  pinMode(pin, INPUT_PULLUP);
  delay(3);
  int idle = digitalRead(pin);

  pinMode(pin, OUTPUT);
  digitalWrite(pin, LOW);
  delayMicroseconds(500);
  pinMode(pin, INPUT_PULLUP);     // Release

  uint32_t t0 = micros();
  uint32_t first_low = 0xFFFFFFFF, low_us = 0;
  bool seen_low = false;
  while (micros() - t0 < 1200) {
    if (digitalRead(pin) == LOW) {
      if (!seen_low) {
        seen_low  = true;
        first_low = micros() - t0;
        low_us    = 0;
      }
      low_us++;
    } else if (seen_low) {
      break;
    }
  }
  Serial.printf("[ow] %s idle=%d first_low=%luus low_dur~%luus\n", tag, idle,
                (unsigned long)first_low,
                (unsigned long)(seen_low ? low_us : 0));
}

// Diagnostic: skip conversion and dump raw responses to READ ROM and READ SCRATCH.
// All 0xFF = command not received (write slot / power issue); 28/FF etc. = command received.
static void ow_probe_dump(int pin) {
  if (!ow_reset(pin)) {
    Serial.println("[ow] Reset no presence");
    return;
  }
  ow_write_byte(pin, OW_CMD_READ_ROM);
  uint8_t rom[8];
  for (int i = 0; i < 8; i++) rom[i] = ow_read_byte(pin);
  Serial.printf("[ow] READ_ROM:");
  for (int i = 0; i < 8; i++) Serial.printf(" %02X", rom[i]);
  Serial.println();

  if (!ow_reset(pin)) {
    Serial.println("[ow] Second reset no presence");
    return;
  }
  ow_write_byte(pin, OW_CMD_SKIP_ROM);
  ow_write_byte(pin, OW_CMD_READ_SCRATCH);
  uint8_t sp[9];
  for (int i = 0; i < 9; i++) sp[i] = ow_read_byte(pin);
  Serial.printf("[ow] Default power-on scratchpad:");
  for (int i = 0; i < 9; i++) Serial.printf(" %02X", sp[i]);
  Serial.println("  (expected 50 05 4B 46 7F FF 0C 10 1C = 85.00C)");
}

// Slow mode: extend slot to 100us (needed by some clone chips / long wires).
static bool ow_read_rom_ex(int pin, uint8_t rom[8], uint16_t slot_us, uint16_t sample_us,
                           uint16_t write1_low_us) {
  if (!ow_reset(pin)) return false;
  // Hand-written 0x33
  uint8_t cmd = OW_CMD_READ_ROM;
  for (uint8_t i = 0; i < 8; i++) {
    bool bit = (cmd >> i) & 1;
    pinMode(pin, OUTPUT);
    digitalWrite(pin, LOW);
    delayMicroseconds(3);
    if (bit) {
      digitalWrite(pin, HIGH);
      delayMicroseconds(write1_low_us);
    } else {
      delayMicroseconds(slot_us > 20 ? slot_us - 20 : 60);
      digitalWrite(pin, HIGH);
      delayMicroseconds(20);
    }
    pinMode(pin, INPUT_PULLUP);
    delayMicroseconds(5);
    ow_recharge(pin, 5);
  }
  for (int k = 0; k < 8; k++) {
    uint8_t b = 0;
    for (int i = 0; i < 8; i++) {
      ow_recharge(pin, 20);
      pinMode(pin, OUTPUT);
      digitalWrite(pin, LOW);
      delayMicroseconds(3);
      pinMode(pin, INPUT_PULLUP);
      delayMicroseconds(sample_us);
      if (digitalRead(pin)) b |= (uint8_t)(1 << i);
      delayMicroseconds(slot_us > sample_us + 6 ? slot_us - sample_us : 20);
    }
    rom[k] = b;
  }
  return ow_crc8(rom, 7) == rom[7];
}

// Slow + multi-parameter sweep: find slot/sample combinations accepted by this device.
static void ow_slow_sweep(int pin) {
  static const uint16_t slots[] = {70, 100, 130};
  static const uint16_t samples[] = {8, 12, 18};
  for (size_t a = 0; a < sizeof(slots) / sizeof(slots[0]); a++)
    for (size_t b = 0; b < sizeof(samples) / sizeof(samples[0]); b++) {
      uint8_t rom[8] = {0};
      bool ok = ow_read_rom_ex(pin, rom, slots[a], samples[b], 8);
      Serial.printf("[s] slot=%3u sample=%2u ROM=", slots[a], samples[b]);
      for (int k = 0; k < 8; k++) Serial.printf(" %02X", rom[k]);
      Serial.println(ok ? "  CRC=OK <==" : "");
      delay(20);
    }
}

// Sweep sample points: optimal sample time varies across clones and cable lengths.
static void ow_scan_sample_points(int pin) {
  static const uint16_t pts[] = {4, 6, 8, 10, 12, 15, 20, 25};
  for (size_t i = 0; i < sizeof(pts) / sizeof(pts[0]); i++) {
    g_ow_sample_us = pts[i];
    uint8_t rom[8] = {0};
    bool ok = ow_read_rom(pin, rom);
    Serial.printf("[t] sample=%2uus ROM=", pts[i]);
    for (int k = 0; k < 8; k++) Serial.printf(" %02X", rom[k]);
    Serial.println(ok ? "  CRC=OK <==" : "  CRC=FAIL");
    delay(30);
  }
  g_ow_sample_us = 12;
}

// Presence pulse only, no temperature: fast check for whether a device is on this pin (~1 ms).
static bool ow_presence(int pin) {
  return ow_reset(pin);
}
