// =====================================================================
//  AgroMind - sensors.h
//  Layer 1: drivers (raw readings)
//  Layer 2: calibration (raw -> real units)
//  Layer 3: measurement (3 replicates -> mean, SD, CV)
// =====================================================================
#pragma once
#include <Arduino.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <math.h>
#include "config.h"

// ======================= Layer 1: drivers =======================
static OneWire oneWire(PIN_DS18B20);
static DallasTemperature ds(&oneWire);

inline void sensorsBegin() {
  analogReadResolution(12);
  pinMode(PIN_RS485_DE, OUTPUT);
  digitalWrite(PIN_RS485_DE, LOW);
  Serial1.begin(NPK_BAUD, SERIAL_8N1, PIN_RS485_RX, PIN_RS485_TX);
  ds.begin();
}

// Temperature in C, NAN if the probe fails
inline float readTempC() {
  ds.requestTemperatures();
  float t = ds.getTempCByIndex(0);
  if (t == DEVICE_DISCONNECTED_C || t == 85.0f) return NAN;
  return t;
}

// Average of ADC_SAMPLES readings, in mV at the GPIO pin
inline float readPinMv(int pin) {
  float s = 0;
  for (int i = 0; i < ADC_SAMPLES; i++) { s += analogReadMilliVolts(pin); delay(3); }
  return s / ADC_SAMPLES;
}

inline float readPhPoMv()    { return readPinMv(PIN_PH) * PH_DIVIDER; }  // voltage at Po
inline float readMoistureMv() { return readPinMv(PIN_MOISTURE); }

inline uint16_t crc16(const uint8_t *buf, int len) {
  uint16_t crc = 0xFFFF;
  for (int pos = 0; pos < len; pos++) {
    crc ^= buf[pos];
    for (int i = 0; i < 8; i++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
  }
  return crc;
}

// Raw N, P, K (mg/kg as reported by the sensor). Returns false on no/invalid reply.
inline bool readNpkRaw(uint16_t out[3]) {
  for (int attempt = 0; attempt < 3; attempt++) {
    uint8_t req[8] = { NPK_ADDR, 0x03, (uint8_t)(NPK_REG >> 8), (uint8_t)(NPK_REG & 0xFF), 0x00, 0x03, 0, 0 };
    uint16_t c = crc16(req, 6);
    req[6] = c & 0xFF; req[7] = c >> 8;
    while (Serial1.available()) Serial1.read();
    digitalWrite(PIN_RS485_DE, HIGH);
    Serial1.write(req, 8);
    Serial1.flush();
    digitalWrite(PIN_RS485_DE, LOW);

    uint8_t resp[16]; int n = 0;
    unsigned long t0 = millis();
    while (millis() - t0 < 800 && n < 11) if (Serial1.available()) resp[n++] = Serial1.read();
    if (n == 11 && resp[0] == NPK_ADDR && resp[1] == 0x03 && resp[2] == 6) {
      uint16_t rc = crc16(resp, 9);
      if ((rc & 0xFF) == resp[9] && (rc >> 8) == resp[10]) {
        for (int i = 0; i < 3; i++) out[i] = (resp[3 + 2 * i] << 8) | resp[4 + 2 * i];
        return true;
      }
    }
    delay(150);
  }
  return false;
}

// ======================= Layer 2: calibration =======================
// pH from Po mV: two-segment line through the 3 buffer points
// (acid side uses 4.01-6.86, alkaline side uses 6.86-9.18), with the
// slope corrected for temperature (Nernst: slope is proportional to kelvin).
inline float phFromMv(float poMv, float tempC) {
  float k = 1.0f;
  if (!isnan(tempC)) k = (tempC + 273.15f) / (PH_CAL_TEMP_C + 273.15f);
  float slope = (poMv >= PH_V686_MV)
                  ? (PH_V401_MV - PH_V686_MV) / (6.86f - 4.01f)    // mV per pH, acid side
                  : (PH_V686_MV - PH_V918_MV) / (9.18f - 6.86f);   // alkaline side
  return 6.86f + (PH_V686_MV - poMv) / (slope * k);
}

// % of saturation moisture from mV (0 = dry point, 100 = saturated point)
inline float moisturePctFromMv(float mv) {
  float pct = (MOIST_DRY_MV - mv) / (MOIST_DRY_MV - MOIST_WET_MV) * 100.0f;
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  return pct;
}

inline float npkCal(float raw, float a, float b) { float v = a + b * raw; return v < 0 ? 0 : v; }

// ======================= Layer 3: measurement =======================
struct Stat {
  int n;
  float vals[N_REPLICATES];
  float mean, sd, cv;   // cv in %
  bool unstable;        // pH never settled within PH_TIMEOUT_S
};

inline void statReset(Stat &s) { s.n = 0; s.mean = s.sd = s.cv = NAN; s.unstable = false; }
inline void statAdd(Stat &s, float v) { if (s.n < N_REPLICATES) s.vals[s.n++] = v; }
inline void statFinish(Stat &s) {
  if (s.n == 0) { s.mean = s.sd = s.cv = NAN; return; }
  float sum = 0; for (int i = 0; i < s.n; i++) sum += s.vals[i];
  s.mean = sum / s.n;
  if (s.n < 2) { s.sd = 0; s.cv = 0; return; }
  float ss = 0; for (int i = 0; i < s.n; i++) ss += (s.vals[i] - s.mean) * (s.vals[i] - s.mean);
  s.sd = sqrtf(ss / (s.n - 1));             // sample SD
  s.cv = s.mean != 0 ? s.sd / fabsf(s.mean) * 100.0f : NAN;
}

// One pH replicate: read every second until PH_STABLE_WINDOW readings stay
// within PH_STABLE_SPAN (or timeout). Returns pH; sets 'unstable' on timeout.
inline float readStablePh(float tempC, bool &unstable, float &poMvOut) {
  float win[PH_STABLE_WINDOW]; int count = 0;
  unsigned long t0 = millis();
  float ph = NAN, po = NAN;
  unstable = false;
  while (true) {
    po = readPhPoMv();
    ph = phFromMv(po, tempC);
    win[count % PH_STABLE_WINDOW] = ph; count++;
    Serial.printf("    pH %.2f  (Po %.0f mV)\n", ph, po);
    if (count >= PH_STABLE_WINDOW) {
      float lo = win[0], hi = win[0];
      float sum = win[0];
      for (int i = 1; i < PH_STABLE_WINDOW; i++) { lo = fminf(lo, win[i]); hi = fmaxf(hi, win[i]); sum += win[i]; }
      if (hi - lo <= PH_STABLE_SPAN) { ph = sum / PH_STABLE_WINDOW; break; }  // average of the steady window
    }
    if (millis() - t0 > (unsigned long)PH_TIMEOUT_S * 1000UL) { unstable = true; break; }
    delay(1000 - ADC_SAMPLES * 3);
  }
  poMvOut = po;
  return ph;
}
