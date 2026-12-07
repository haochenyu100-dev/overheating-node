// ============================================================================
//  bmp280.h -- BMP280/BME280 barometer (bare I2C, no third-party library)
//
//  Why hand-written: the AHT20 carrier board also has a 0x77 (BMP280) included,
//  but external libraries require network access to install. This implements the
//  Bosch datasheet compensation algorithm directly over Wire with zero network deps.
//
//  API:
//    bmp280_init(&Wire) -> bool        Read chip ID + calibration coeffs + config
//    bmp280_read(pa, t_c) -> bool      Read once (Pa, °C)
//
//  Registers (BMP280 and BME280 share identical pressure/temp registers; only ID differs):
//    0xD0 id(0x58=BMP280, 0x60=BME280)  0x88..0xA1 calib  0xF7..0xFA data
//    0xF4 ctrl_meas  0xF5 config
// ============================================================================
#pragma once
#include <Arduino.h>
#include <Wire.h>

static uint8_t  bmp_addr = 0x77;
static bool     bmp_ok   = false;
static int32_t  bmp_t_fine = 0;

// Calibration coefficients (Bosch naming, do not rename)
static uint16_t dig_T1; static int16_t dig_T2, dig_T3;
static uint16_t dig_P1; static int16_t dig_P2, dig_P3, dig_P4, dig_P5,
                                        dig_P6, dig_P7, dig_P8, dig_P9;

static uint8_t bmp_read8(uint8_t reg) {
  Wire.beginTransmission(bmp_addr);
  Wire.write(reg);
  if (Wire.endTransmission() != 0) return 0xFF;
  if (Wire.requestFrom((int)bmp_addr, 1) != 1) return 0xFF;
  return Wire.read();
}

static bool bmp_read_buf(uint8_t reg, uint8_t *buf, uint8_t n) {
  Wire.beginTransmission(bmp_addr);
  Wire.write(reg);
  if (Wire.endTransmission() != 0) return false;
  if (Wire.requestFrom((int)bmp_addr, (int)n) != n) return false;
  for (uint8_t i = 0; i < n; i++) buf[i] = Wire.read();
  return true;
}

static bool bmp280_init(TwoWire *bus) {
  (void)bus;
  uint8_t id = bmp_read8(0xD0);
  if (id != 0x58 && id != 0x60) {         // 0x58=BMP280 0x60=BME280
    bmp_ok = false;
    return false;
  }
  uint8_t c[24];
  if (!bmp_read_buf(0x88, c, 24)) { bmp_ok = false; return false; }
  dig_T1 = (uint16_t)(c[0]  | (c[1]  << 8));
  dig_T2 = (int16_t) (c[2]  | (c[3]  << 8));
  dig_T3 = (int16_t) (c[4]  | (c[5]  << 8));
  dig_P1 = (uint16_t)(c[6]  | (c[7]  << 8));
  dig_P2 = (int16_t) (c[8]  | (c[9]  << 8));
  dig_P3 = (int16_t) (c[10] | (c[11] << 8));
  dig_P4 = (int16_t) (c[12] | (c[13] << 8));
  dig_P5 = (int16_t) (c[14] | (c[15] << 8));
  dig_P6 = (int16_t) (c[16] | (c[17] << 8));
  dig_P7 = (int16_t) (c[18] | (c[19] << 8));
  dig_P8 = (int16_t) (c[20] | (c[21] << 8));
  dig_P9 = (int16_t) (c[22] | (c[23] << 8));
  if (dig_T1 == 0 || dig_P1 == 0) { bmp_ok = false; return false; }   // All zeros = not connected properly

  // config: standby 0.5ms, IIR filter x4; ctrl_meas: T x2, P x16, normal mode
  Wire.beginTransmission(bmp_addr); Wire.write(0xF5); Wire.write(0x08); Wire.endTransmission();
  Wire.beginTransmission(bmp_addr); Wire.write(0xF4); Wire.write(0x57); Wire.endTransmission();
  bmp_ok = true;
  return true;
}

// Single read: pa in Pascals, t_c in Celsius. Returns false on read failure (caller sets NAN, do not reuse stale value)
static bool bmp280_read(float &pa, float &t_c) {
  if (!bmp_ok) return false;
  uint8_t d[6];
  if (!bmp_read_buf(0xF7, d, 6)) return false;
  int32_t adc_P = ((int32_t)d[0] << 12) | ((int32_t)d[1] << 4) | (d[2] >> 4);
  int32_t adc_T = ((int32_t)d[3] << 12) | ((int32_t)d[4] << 4) | (d[5] >> 4);

  // --- Temperature compensation (Bosch reference implementation, integer) ---
  int32_t var1 = ((((adc_T >> 3) - ((int32_t)dig_T1 << 1))) * ((int32_t)dig_T2)) >> 11;
  int32_t var2 = (((((adc_T >> 4) - ((int32_t)dig_T1)) *
                    ((adc_T >> 4) - ((int32_t)dig_T1))) >> 12) * ((int32_t)dig_T3)) >> 14;
  bmp_t_fine = var1 + var2;
  t_c = (float)((bmp_t_fine * 5 + 128) >> 8) / 100.0f;

  // --- Pressure compensation ---
  int64_t p1, p2;
  p1 = ((int64_t)bmp_t_fine) - 128000;
  p2 = p1 * p1 * (int64_t)dig_P6;
  p2 = p2 + ((p1 * (int64_t)dig_P5) << 17);
  p2 = p2 + (((int64_t)dig_P4) << 35);
  p1 = ((p1 * p1 * (int64_t)dig_P3) >> 8) + ((p1 * (int64_t)dig_P2) << 12);
  p1 = (((((int64_t)1) << 47) + p1)) * ((int64_t)dig_P1) >> 33;
  if (p1 == 0) return false;
  int64_t p = 1048576 - adc_P;
  p = (((p << 31) - p2) * 3125) / p1;
  p1 = (((int64_t)dig_P9) * (p >> 13) * (p >> 13)) >> 25;
  p2 = (((int64_t)dig_P8) * p) >> 19;
  p = ((p + p1 + p2) >> 8) + (((int64_t)dig_P7) << 4);

  pa = (float)p / 256.0f;
  // Reject physically impossible values immediately; never treat 0 Pa as valid
  if (pa < 30000.0f || pa > 110000.0f) return false;
  return true;
}
