/*
  AgroMind - Sensor Test Sketch (Cycle 1: sensor integration)
  Board: ESP32-S3-DevKitC-1-N16R8
  Arduino IDE settings:
    Board: "ESP32S3 Dev Module"
    Flash Size: 16MB, PSRAM: "OPI PSRAM"
    USB CDC On Boot: "Disabled" when plugged into the UART/COM port (CH343)
  Serial Monitor: 115200 baud, line ending "Newline"

  Libraries (Library Manager): OneWire, DallasTemperature

  ---------------- WIRING ----------------
  DS18B20 (3.3V):     VCC -> 3V3, GND -> GND, DATA -> GPIO 5
                      4.7k resistor between DATA and 3V3
  Capacitive moisture v2.0 (3.3V):
                      VCC -> 3V3, GND -> GND, AOUT -> GPIO 1
  PH-4502C board (5V): V+ -> 5V, G -> GND,
                      Po -> 10k -> GPIO 2 -> 20k -> GND   (voltage divider)
                      (Do and To pins: leave unconnected)
  MAX3485 RS485 module (3.3V):
                      VCC -> 3V3, GND -> GND
                      RO  -> GPIO 18 (RX)
                      DI  -> GPIO 17 (TX)
                      DE + RE (tied together) -> GPIO 4
                      A -> NPK yellow, B -> NPK blue
  NPK sensor (5V):    brown -> 5V, black -> GND
  ALL GROUNDS COMMON. Do not use GPIO 35, 36, 37 (used by PSRAM on N16R8).

  ---------------- SERIAL COMMANDS ----------------
  help        show commands
  read        one reading of all sensors
  stream      toggle CSV output every 2 s (copy into Excel)
  rep         repeatability test: 3 readings, 60 s apart, prints mean, SD, CV
  ph686       store pH 6.86 buffer point   (probe in buffer, wait ~1 min first)
  ph401       store pH 4.01 buffer point
  ph918       store pH 9.18 buffer point
  phclear     erase pH calibration
  air         store moisture "dry" point (sensor in air)
  water       store moisture "wet" point (sensor in water up to the line)
  npk         read NPK once and print raw Modbus result
  baud4800 / baud9600   change NPK baud rate
  addr N      change NPK Modbus address (e.g. "addr 1")
*/

#include <OneWire.h>
#include <DallasTemperature.h>
#include <Preferences.h>
#include <math.h>

// Declared at top so Arduino auto-prototypes can see it
struct Reading { float tempC, moistMv, moistPct, phMv, ph, N, P, K; };

// ---------- Pins ----------
const int PIN_DS18B20  = 5;
const int PIN_MOISTURE = 1;   // ADC1
const int PIN_PH       = 2;   // ADC1
const int PIN_RS485_RX = 18;
const int PIN_RS485_TX = 17;
const int PIN_RS485_DE = 4;

// ---------- Constants ----------
const float PH_DIVIDER = 1.5f;   // 10k (top) + 20k (bottom): Vboard = Vadc * 30/20
const int   ADC_SAMPLES = 30;
const float PH_ISO = 7.0f;       // isopotential point used for temperature compensation

// NPK register map (common for this sensor type - CONFIRM WITH DATASHEET)
const uint16_t REG_N = 0x001E;   // N, P, K are read as 3 consecutive registers

OneWire oneWire(PIN_DS18B20);
DallasTemperature ds(&oneWire);
Preferences prefs;

// ---------- Calibration data (saved in flash) ----------
float phV686 = NAN, phV401 = NAN, phV918 = NAN;  // board voltage (mV) at each buffer
float phCalTemp = 25.0f;                          // temperature during calibration
float moistAir = NAN, moistWater = NAN;           // mV
uint32_t npkBaud = 9600;
uint8_t  npkAddr = 1;

bool streaming = false;
unsigned long lastStream = 0;

// ================= Helpers =================
float readMilliVolts(int pin) {
  uint32_t sum = 0;
  for (int i = 0; i < ADC_SAMPLES; i++) {
    sum += analogReadMilliVolts(pin);
    delay(5);
  }
  return (float)sum / ADC_SAMPLES;
}

float readTempC() {
  ds.requestTemperatures();
  float t = ds.getTempCByIndex(0);
  if (t == DEVICE_DISCONNECTED_C) return NAN;
  return t;
}

// ---------- Moisture ----------
float moistureMv() { return readMilliVolts(PIN_MOISTURE); }

float moisturePercent(float mv) {
  if (isnan(moistAir) || isnan(moistWater) || moistAir == moistWater) return NAN;
  float pct = (moistAir - mv) / (moistAir - moistWater) * 100.0f;  // higher mV = drier
  return constrain(pct, 0.0f, 100.0f);
}

// ---------- pH ----------
float phBoardMv() { return readMilliVolts(PIN_PH) * PH_DIVIDER; }

// Least-squares line pH = m*mV + b through the stored buffer points
bool phFit(float &m, float &b) {
  float xs[3], ys[3]; int n = 0;
  if (!isnan(phV401)) { xs[n] = phV401; ys[n] = 4.01f; n++; }
  if (!isnan(phV686)) { xs[n] = phV686; ys[n] = 6.86f; n++; }
  if (!isnan(phV918)) { xs[n] = phV918; ys[n] = 9.18f; n++; }
  if (n < 2) return false;
  float sx = 0, sy = 0, sxx = 0, sxy = 0;
  for (int i = 0; i < n; i++) { sx += xs[i]; sy += ys[i]; sxx += xs[i]*xs[i]; sxy += xs[i]*ys[i]; }
  float d = n * sxx - sx * sx;
  if (fabs(d) < 1e-6) return false;
  m = (n * sxy - sx * sy) / d;
  b = (sy - m * sx) / n;
  return true;
}

// Returns temperature-compensated pH (NAN if not calibrated)
float phValue(float mv, float tempC) {
  float m, b;
  if (!phFit(m, b)) return NAN;
  float phCal = m * mv + b;                       // pH at calibration temperature
  if (isnan(tempC)) return phCal;
  // Nernst slope scales with absolute temperature
  return PH_ISO + (phCal - PH_ISO) * (phCalTemp + 273.15f) / (tempC + 273.15f);
}

// ---------- RS485 / Modbus RTU ----------
uint16_t crc16(const uint8_t *buf, int len) {
  uint16_t crc = 0xFFFF;
  for (int pos = 0; pos < len; pos++) {
    crc ^= buf[pos];
    for (int i = 0; i < 8; i++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
  }
  return crc;
}

void rs485Begin() {
  Serial1.end();
  Serial1.begin(npkBaud, SERIAL_8N1, PIN_RS485_RX, PIN_RS485_TX);
}

// Reads `count` holding registers starting at `reg`. Returns true on valid reply.
bool modbusRead(uint8_t addr, uint16_t reg, uint16_t count, uint16_t *out, bool verbose) {
  uint8_t req[8] = { addr, 0x03, (uint8_t)(reg >> 8), (uint8_t)reg,
                     (uint8_t)(count >> 8), (uint8_t)count, 0, 0 };
  uint16_t c = crc16(req, 6);
  req[6] = c & 0xFF; req[7] = c >> 8;

  while (Serial1.available()) Serial1.read();     // clear old bytes
  digitalWrite(PIN_RS485_DE, HIGH);               // transmit
  Serial1.write(req, 8);
  Serial1.flush();
  digitalWrite(PIN_RS485_DE, LOW);                // receive

  const int expected = 5 + 2 * count;
  uint8_t resp[32]; int n = 0;
  unsigned long t0 = millis();
  while (millis() - t0 < 1000 && n < expected) {
    if (Serial1.available()) resp[n++] = Serial1.read();
  }

  if (verbose) {
    Serial.print("  TX: ");
    for (int i = 0; i < 8; i++) Serial.printf("%02X ", req[i]);
    Serial.print("\n  RX: ");
    for (int i = 0; i < n; i++) Serial.printf("%02X ", resp[i]);
    Serial.printf("(%d bytes)\n", n);
  }

  if (n < expected) return false;
  if (resp[0] != addr || resp[1] != 0x03 || resp[2] != 2 * count) return false;
  uint16_t rc = crc16(resp, expected - 2);
  if ((rc & 0xFF) != resp[expected - 2] || (rc >> 8) != resp[expected - 1]) return false;

  for (int i = 0; i < count; i++) out[i] = (resp[3 + 2*i] << 8) | resp[4 + 2*i];
  return true;
}

bool readNPK(float &N, float &P, float &K, bool verbose = false) {
  uint16_t v[3];
  for (int attempt = 0; attempt < 3; attempt++) {
    if (modbusRead(npkAddr, REG_N, 3, v, verbose)) {
      N = v[0]; P = v[1]; K = v[2];               // mg/kg (raw, before lab correction)
      return true;
    }
    delay(200);
  }
  N = P = K = NAN;
  return false;
}

// ================= Reading =================

Reading takeReading() {
  Reading r;
  r.tempC    = readTempC();
  r.moistMv  = moistureMv();
  r.moistPct = moisturePercent(r.moistMv);
  r.phMv     = phBoardMv();
  r.ph       = phValue(r.phMv, r.tempC);
  readNPK(r.N, r.P, r.K);
  return r;
}

void printReading(const Reading &r) {
  Serial.println("----------------------------------------");
  Serial.printf("Temperature : %.2f C\n", r.tempC);
  Serial.printf("Moisture    : %.0f mV  |  %.1f %% (air/water scale)\n", r.moistMv, r.moistPct);
  Serial.printf("pH          : %.0f mV  |  pH %.2f\n", r.phMv, r.ph);
  if (isnan(r.N)) Serial.println("NPK         : no response (check wiring, A/B swap, baud, addr)");
  else Serial.printf("NPK         : N %.0f  P %.0f  K %.0f  mg/kg (uncorrected)\n", r.N, r.P, r.K);
  Serial.println("----------------------------------------");
}

void printCsvHeader() {
  Serial.println("time_s,temp_C,moist_mV,moist_pct,ph_mV,pH,N_mgkg,P_mgkg,K_mgkg");
}

void printCsv(const Reading &r) {
  Serial.printf("%.1f,%.2f,%.0f,%.1f,%.0f,%.2f,%.0f,%.0f,%.0f\n",
                millis() / 1000.0, r.tempC, r.moistMv, r.moistPct, r.phMv, r.ph, r.N, r.P, r.K);
}

// ---------- Repeatability test: 3 readings, 60 s apart ----------
void stats(const char *name, float a, float b, float c) {
  float x[3] = {a, b, c};
  for (int i = 0; i < 3; i++) if (isnan(x[i])) { Serial.printf("%-12s: missing data\n", name); return; }
  float mean = (a + b + c) / 3.0f;
  float sd = sqrtf(((a-mean)*(a-mean) + (b-mean)*(b-mean) + (c-mean)*(c-mean)) / 2.0f);
  float cv = (mean != 0) ? sd / fabs(mean) * 100.0f : NAN;
  Serial.printf("%-12s: %.2f, %.2f, %.2f | mean %.2f  SD %.3f  CV %.2f %%\n", name, a, b, c, mean, sd, cv);
}

void repeatability() {
  Reading r[3];
  for (int i = 0; i < 3; i++) {
    Serial.printf("Replicate %d of 3: stabilizing 30 s...\n", i + 1);
    delay(30000);                                  // stabilization time per reading
    r[i] = takeReading();
    printReading(r[i]);
    if (i < 2) { Serial.println("Waiting 30 s before next replicate..."); delay(30000); }
  }
  Serial.println("===== Repeatability summary =====");
  stats("Temp (C)",   r[0].tempC,    r[1].tempC,    r[2].tempC);
  stats("Moist (mV)", r[0].moistMv,  r[1].moistMv,  r[2].moistMv);
  stats("pH",         r[0].ph,       r[1].ph,       r[2].ph);
  stats("N (mg/kg)",  r[0].N,        r[1].N,        r[2].N);
  stats("P (mg/kg)",  r[0].P,        r[1].P,        r[2].P);
  stats("K (mg/kg)",  r[0].K,        r[1].K,        r[2].K);
}

// ================= Calibration storage =================
void loadCal() {
  prefs.begin("agromind", true);
  phV686 = prefs.getFloat("phV686", NAN);
  phV401 = prefs.getFloat("phV401", NAN);
  phV918 = prefs.getFloat("phV918", NAN);
  phCalTemp = prefs.getFloat("phT", 25.0f);
  moistAir = prefs.getFloat("mAir", NAN);
  moistWater = prefs.getFloat("mWater", NAN);
  npkBaud = prefs.getUInt("baud", 9600);
  npkAddr = prefs.getUChar("addr", 1);
  prefs.end();
}

void saveCal() {
  prefs.begin("agromind", false);
  prefs.putFloat("phV686", phV686);
  prefs.putFloat("phV401", phV401);
  prefs.putFloat("phV918", phV918);
  prefs.putFloat("phT", phCalTemp);
  prefs.putFloat("mAir", moistAir);
  prefs.putFloat("mWater", moistWater);
  prefs.putUInt("baud", npkBaud);
  prefs.putUChar("addr", npkAddr);
  prefs.end();
}

void storePhPoint(float &slot, float bufferPh) {
  float t = readTempC();
  float mv = phBoardMv();
  slot = mv;
  if (!isnan(t)) phCalTemp = t;
  saveCal();
  Serial.printf("Stored pH %.2f buffer: %.0f mV at %.2f C\n", bufferPh, mv, phCalTemp);
  float m, b;
  if (phFit(m, b)) {
    // Ideal glass electrode: about -59.16 mV per pH at 25 C (after board gain this differs)
    Serial.printf("Current fit: pH = %.5f * mV + %.3f\n", m, b);
  } else {
    Serial.println("Store at least one more buffer point to compute pH.");
  }
}

void showHelp() {
  Serial.println("\nCommands: help, read, stream, rep, ph686, ph401, ph918, phclear,");
  Serial.println("          air, water, npk, baud4800, baud9600, addr N");
  Serial.printf("NPK: %lu baud, address %u\n", (unsigned long)npkBaud, npkAddr);
  Serial.printf("pH cal (mV): 4.01=%.0f  6.86=%.0f  9.18=%.0f  at %.1f C\n", phV401, phV686, phV918, phCalTemp);
  Serial.printf("Moisture cal (mV): air=%.0f  water=%.0f\n\n", moistAir, moistWater);
}

void handleCommand(String cmd) {
  cmd.trim(); cmd.toLowerCase();
  if (cmd == "help") showHelp();
  else if (cmd == "read") printReading(takeReading());
  else if (cmd == "stream") { streaming = !streaming; if (streaming) printCsvHeader(); Serial.printf("Stream %s\n", streaming ? "ON" : "OFF"); }
  else if (cmd == "rep") repeatability();
  else if (cmd == "ph686") storePhPoint(phV686, 6.86f);
  else if (cmd == "ph401") storePhPoint(phV401, 4.01f);
  else if (cmd == "ph918") storePhPoint(phV918, 9.18f);
  else if (cmd == "phclear") { phV686 = phV401 = phV918 = NAN; saveCal(); Serial.println("pH calibration cleared."); }
  else if (cmd == "air") { moistAir = moistureMv(); saveCal(); Serial.printf("Moisture AIR point: %.0f mV\n", moistAir); }
  else if (cmd == "water") { moistWater = moistureMv(); saveCal(); Serial.printf("Moisture WATER point: %.0f mV\n", moistWater); }
  else if (cmd == "npk") {
    float N, P, K;
    if (readNPK(N, P, K, true)) Serial.printf("N %.0f  P %.0f  K %.0f mg/kg\n", N, P, K);
    else Serial.println("No valid reply. Try: swap A/B wires, baud4800, or check 5V/GND.");
  }
  else if (cmd == "baud4800") { npkBaud = 4800; saveCal(); rs485Begin(); Serial.println("NPK baud = 4800"); }
  else if (cmd == "baud9600") { npkBaud = 9600; saveCal(); rs485Begin(); Serial.println("NPK baud = 9600"); }
  else if (cmd.startsWith("addr ")) {
    int a = cmd.substring(5).toInt();
    if (a >= 1 && a <= 247) { npkAddr = a; saveCal(); Serial.printf("NPK address = %d\n", a); }
    else Serial.println("Address must be 1-247");
  }
  else if (cmd.length()) Serial.println("Unknown command. Type: help");
}

// ================= Setup / Loop =================
void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println("\n=== AgroMind Sensor Test ===");

  analogReadResolution(12);                       // default attenuation reads ~0-3.1 V

  pinMode(PIN_RS485_DE, OUTPUT);
  digitalWrite(PIN_RS485_DE, LOW);

  ds.begin();
  Serial.printf("DS18B20 devices found: %d\n", ds.getDeviceCount());

  loadCal();
  rs485Begin();
  showHelp();
}

void loop() {
  if (Serial.available()) handleCommand(Serial.readStringUntil('\n'));

  if (streaming && millis() - lastStream >= 2000) {
    lastStream = millis();
    printCsv(takeReading());
  }
}
