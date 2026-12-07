// DS18B20 read layer (bit-banged via OneWire library)
//
// -- Why readings live here instead of the hand-written timing in src/ds1wire.h --
// The hand-written version (ds1wire.h) was originally the project's only 1-Wire
// implementation, but it had a fatal flaw: it detected the presence pulse after
// reset, yet byte reads always produced garbled ROMs -- across sample points from
// 4us to 25us and slots from 70us to 130us, CRC failed every time (e.g., B0 E7 00
// 60 FF FF FF FF). On the exact same wire and probe, switching to the OneWire
// library immediately read 28 4F 3D DC 00 00 00 34 (CRC OK).
//
// Conclusion: hardware was fine; our manual edge/release timing was off. So:
//   * Actual temperature reads go through this file (proven OneWire library);
//   * ds1wire.h is kept only for bus diagnostics (reset, presence pulse, pin
//     scan, timing sweep), where tens-of-microseconds coarse checks suffice and
//     byte-level accuracy is not required.
//
// Lesson worth noting in the report: blaming hardware failure for a protocol-
// layer read issue is premature; reproduce with a mature third-party library first.
//
// -- Threading / timing contract --
// ds_lib_read_temp() blocks the main loop with delay(400) and may only be used
// during init and diagnostics. The main loop must use the two-phase pattern
// (start_convert -> fetch on next tick); otherwise an 11-bit conversion (375 ms)
// stalls sampling, alarm cadence, and OLED refresh.
#pragma once

#include <Arduino.h>
#include <OneWire.h>

#include "ds1wire.h"   // Only to reuse ow_crc8() and diagnostic constants below

// DS18B20 command codes (1-Wire ROM and function layers; only used ones listed)
static const uint8_t DS_CMD_CONVERT_T     = 0x44;  // Start temperature conversion
static const uint8_t DS_CMD_WRITE_SCRATCH = 0x4E;  // Write TH/TL/config registers
static const uint8_t DS_CMD_READ_SCRATCH  = 0xBE;  // Read 9-byte scratchpad

// Reason for last failure, printed in serial logs (much more useful than "read failed"):
//   0 = Success
//   1 = No presence pulse on reset when starting conversion (empty bus / unpowered probe)
//   2 = No presence pulse on reset when fetching data
//   3 = CRC mismatch (bit error: long wire, weak pull-up, or timing interrupted)
//   4 = Physically impossible data (all zeros or config register == 0), bus stuck low
static uint8_t g_ds_err = 0;

// Set resolution to 9-12 bits. 11-bit = 0.125 °C, 375 ms conversion, is the project default:
// 12-bit takes 750 ms (too tight for a 1 s tick); 10-bit is 0.25 °C (too coarse for
// detecting a 0.1 °C room warming trend).
// Must use the library here to reliably write 0x4E; manual write slots were not verified.
static bool ds_lib_set_resolution(int pin, uint8_t bits) {
  if (bits < 9) bits = 9;
  if (bits > 12) bits = 12;
  // Config register encoding: 00=9bit 01=10bit 10=11bit 11=12bit; lower bits stay at 0x1F
  const uint8_t cfg = (uint8_t)(0x1F | ((bits - 9) << 5));
  OneWire bus(pin);
  if (!bus.reset()) return false;
  bus.skip();                    // Single device on bus; skip ROM matching
  bus.write(DS_CMD_WRITE_SCRATCH);  // 0x4E
  bus.write(0x4B);               // TH: high-temp alarm (unused here, factory default)
  bus.write(0x46);               // TL: low-temp alarm
  bus.write(cfg);                // Resolution
  return bus.reset();            // Confirm write with a reset
}

// Start a temperature conversion (0x44). Returns true if a device responded to reset.
// Asynchronous: returns immediately; wait 375 ms (11-bit) before calling fetch.
static bool ds_lib_start_convert(int pin) {
  OneWire bus(pin);
  if (!bus.reset()) {
    g_ds_err = 1;
    return false;
  }
  bus.skip();
  bus.write(DS_CMD_CONVERT_T, 1);
  return true;
}

// Fetch the previous conversion result.
// Two-layer validation, both mandatory:
//   1) CRC8 -- catches bit errors;
//   2) Physical plausibility -- when the bus is stuck low, the scratchpad reads
//      all 0x00, and CRC8(8 zeros) happens to equal 0, passing CRC "validly"
//      and reporting 0.00 °C forever. Check sp[4] (config register, only valid
//      values are 1F/3F/5F/7F) and reject all-zero scratchpads.
static bool ds_lib_fetch_temp(int pin, float &out) {
  out = NAN;
  OneWire bus(pin);
  if (!bus.reset()) {
    g_ds_err = 2;
    return false;
  }
  bus.skip();
  bus.write(DS_CMD_READ_SCRATCH, 0);  // 0xBE
  uint8_t sp[9];
  for (int i = 0; i < 9; i++) sp[i] = bus.read();

  if (ow_crc8(sp, 8) != sp[8]) {
    g_ds_err = 3;
    return false;
  }
  bool all_zero = true;
  for (int i = 0; i < 9; i++)
    if (sp[i] != 0) all_zero = false;
  if (all_zero || sp[4] == 0) {
    g_ds_err = 4;
    return false;
  }
  // Temperature is 16-bit signed fixed-point in 1/16 °C units, little-endian across 2 bytes
  int16_t raw = (int16_t)((sp[1] << 8) | sp[0]);
  float t = raw * 0.0625f;
  if (t < -55.0f || t > 125.0f) {   // DS18B20 measurement range
    g_ds_err = 4;
    return false;
  }
  g_ds_err = 0;
  out = t;
  return true;
}

// Blocking single-shot read (~400 ms). Only for resolution setup, init, and diagnostics.
static bool ds_lib_read_temp(int pin, float &out) {
  if (!ds_lib_start_convert(pin)) return false;
  delay(400);                       // 11-bit conversion is 375 ms; +25 ms margin
  return ds_lib_fetch_temp(pin, out);
}

// Read 8-byte ROM (last byte is CRC8). First byte 0x28 is the DS18B20 family code,
// used to show the probe ID on screen and confirm a real device is on the bus.
static bool ds_lib_read_rom(int pin, uint8_t rom[8]) {
  OneWire bus(pin);
  for (int i = 0; i < 8; i++) rom[i] = 0;
  if (!bus.reset()) return false;
  bus.write(OW_CMD_READ_ROM, 1);    // 0x33, valid for single-device bus without search
  for (int i = 0; i < 8; i++) rom[i] = bus.read();
  return ow_crc8(rom, 7) == rom[7];
}
