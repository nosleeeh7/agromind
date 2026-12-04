/*
  AgroMind - Sensor Status Tester
  Checks if each sensor is connected and responding, then prints a status
  table every 5 seconds.

  Board: ESP32S3 Dev Module | Flash 16MB | PSRAM: OPI PSRAM
  USB CDC On Boot: Disabled (USB cable on the COM/UART port)
  Serial Monitor: 115200 baud, "Newline"
  Libraries: OneWire, DallasTemperature

  Same wiring as agromind_sensor_test.ino:
    DS18B20   DATA -> GPIO 5 (4.7k to 3V3)
    Moisture  AOUT -> GPIO 1
    PH-4502C  Po -> 10k -> GPIO 2 -> 20k -> GND
    MAX3485   RO -> GPIO 18, DI -> GPIO 17, DE+RE -> GPIO 4
    NPK       A/B -> MAX3485 A/B, power 5V

  Commands (type in Serial Monitor):
    s      scan now
    p      pause / resume auto scan
*/

#include <OneWire.h>
#include <DallasTemperature.h>
#include <math.h>

// Declared at top so Arduino auto-prototypes can see it
enum Status { ST_OK, ST_CHECK, ST_FAIL };
struct Result { Status st; String value; String note; };

// ---------- Pins ----------
const int PIN_DS18B20  = 5;
const int PIN_MOISTURE = 1;
const int PIN_PH       = 2;
const int PIN_RS485_RX = 18;
const int PIN_RS485_TX = 17;
const int PIN_RS485_DE = 4;

const float PH_DIVIDER = 1.5f;        // 10k + 20k divider
const uint8_t  NPK_ADDR = 1;
const uint16_t NPK_REG  = 0x001E;     // N, P, K (confirm with datasheet)

OneWire oneWire(PIN_DS18B20);
DallasTemperature ds(&oneWire);

uint32_t npkBaud = 9600;              // auto-switches to 4800 if needed
bool paused = false;
unsigned long lastScan = 0;
int scanCount = 0;

// ================= Helpers =================
// Mean and standard deviation of N ADC samples (mV)
void sampleMv(int pin, int n, float &mean, float &sd) {
  float s = 0, s2 = 0;
  for (int i = 0; i < n; i++) {
    float v = analogReadMilliVolts(pin);
    s += v; s2 += v * v;
    delay(4);
  }
  mean = s / n;
  float var = s2 / n - mean * mean;
  sd = var > 0 ? sqrtf(var) : 0;
}

const char *label(Status s) {
  if (s == ST_OK) return "OK       ";
  if (s == ST_CHECK) return "CHECK    ";
  return "NOT FOUND";
}

// ================= DS18B20 =================
Result checkDS18B20() {
  Result r;
  ds.begin();
  int count = ds.getDeviceCount();
  if (count == 0) {
    r.st = ST_FAIL; r.value = "-";
    r.note = "No device. Check yellow->GPIO5, 4.7k to 3V3, red/black";
    return r;
  }
  ds.requestTemperatures();
  float t = ds.getTempCByIndex(0);
  if (t == DEVICE_DISCONNECTED_C) {
    r.st = ST_FAIL; r.value = "-127 C";
    r.note = "Found but no data. Check 4.7k pull-up and GND";
  } else if (t == 85.0f) {
    r.st = ST_CHECK; r.value = "85.00 C";
    r.note = "Power-on default value. Check red wire is on 3V3";
  } else if (t < -10 || t > 60) {
    r.st = ST_CHECK; r.value = String(t, 2) + " C";
    r.note = "Out of normal range";
  } else {
    r.st = ST_OK; r.value = String(t, 2) + " C";
    r.note = String(count) + " probe(s) on the bus";
  }
  return r;
}

// ================= Capacitive moisture =================
Result checkMoisture() {
  Result r;
  float mean, sd;
  sampleMv(PIN_MOISTURE, 40, mean, sd);
  r.value = String(mean, 0) + " mV";
  if (mean < 150) {
    r.st = ST_FAIL; r.note = "No signal. Check VCC 3V3 and AOUT->GPIO1";
  } else if (sd > 120) {
    r.st = ST_FAIL; r.note = "Unstable (floating pin?). Check AOUT wire";
  } else if (mean > 3000) {
    r.st = ST_CHECK; r.note = "Too high. Is VCC on 5V? Use 3V3";
  } else {
    r.st = ST_OK;
    r.note = mean > 2000 ? "Dry / in air" : (mean < 1500 ? "Wet / in water or soil" : "Moist");
  }
  return r;
}

// ================= PH-4502C =================
Result checkPH() {
  Result r;
  float mean, sd;
  sampleMv(PIN_PH, 40, mean, sd);
  float po = mean * PH_DIVIDER;            // voltage at the board's Po pin
  r.value = "Po " + String(po / 1000.0f, 2) + " V";
  if (po < 200) {
    r.st = ST_FAIL; r.note = "No signal. Check V+ 5V, Po->10k->GPIO2, 20k to GND";
  } else if (po > 4800) {
    r.st = ST_CHECK; r.note = "Saturated. Adjust offset pot / check probe";
  } else if (sd * PH_DIVIDER > 150) {
    r.st = ST_CHECK; r.note = "Noisy. Check BNC probe and common GND";
  } else if (po < 1000 || po > 4000) {
    r.st = ST_CHECK; r.note = "Board OK but far from 2.5 V. Adjust offset pot";
  } else {
    r.st = ST_OK; r.note = "Board responding (BNC shorted should read 2.50 V)";
  }
  return r;
}

// ================= RS485 NPK =================
uint16_t crc16(const uint8_t *buf, int len) {
  uint16_t crc = 0xFFFF;
  for (int pos = 0; pos < len; pos++) {
    crc ^= buf[pos];
    for (int i = 0; i < 8; i++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
  }
  return crc;
}

// Returns: 2 = valid reply, 1 = bytes received but invalid, 0 = nothing
int npkTry(uint32_t baud, uint16_t *out) {
  Serial1.end();
  Serial1.begin(baud, SERIAL_8N1, PIN_RS485_RX, PIN_RS485_TX);
  delay(20);
  uint8_t req[8] = { NPK_ADDR, 0x03, (uint8_t)(NPK_REG >> 8), (uint8_t)NPK_REG, 0x00, 0x03, 0, 0 };
  uint16_t c = crc16(req, 6);
  req[6] = c & 0xFF; req[7] = c >> 8;

  while (Serial1.available()) Serial1.read();
  digitalWrite(PIN_RS485_DE, HIGH);
  Serial1.write(req, 8);
  Serial1.flush();
  digitalWrite(PIN_RS485_DE, LOW);

  uint8_t resp[16]; int n = 0;
  unsigned long t0 = millis();
  while (millis() - t0 < 800 && n < 11) {
    if (Serial1.available()) resp[n++] = Serial1.read();
  }
  if (n == 0) return 0;
  if (n < 11 || resp[0] != NPK_ADDR || resp[1] != 0x03 || resp[2] != 6) return 1;
  uint16_t rc = crc16(resp, 9);
  if ((rc & 0xFF) != resp[9] || (rc >> 8) != resp[10]) return 1;
  for (int i = 0; i < 3; i++) out[i] = (resp[3 + 2 * i] << 8) | resp[4 + 2 * i];
  return 2;
}

Result checkNPK() {
  Result r;
  uint16_t v[3];
  uint32_t bauds[2] = { npkBaud, (uint32_t)(npkBaud == 9600 ? 4800 : 9600) };
  bool garbled = false;
  for (int b = 0; b < 2; b++) {
    for (int attempt = 0; attempt < 2; attempt++) {
      int res = npkTry(bauds[b], v);
      if (res == 2) {
        npkBaud = bauds[b];
        r.st = ST_OK;
        r.value = "N" + String(v[0]) + " P" + String(v[1]) + " K" + String(v[2]);
        r.note = "Modbus reply at " + String(npkBaud) + " baud, addr " + String(NPK_ADDR) + " (mg/kg, raw)";
        return r;
      }
      if (res == 1) garbled = true;
      delay(100);
    }
  }
  if (garbled) {
    r.st = ST_CHECK; r.value = "garbled";
    r.note = "Bytes received but invalid. Swap A/B or check baud/address";
  } else {
    r.st = ST_FAIL; r.value = "-";
    r.note = "No reply at 9600/4800. Check 5V brown, GND, RO/DI/DE+RE, A/B";
  }
  return r;
}

// ================= Report =================
void printRow(const char *name, const Result &r) {
  Serial.printf("| %-16s | %s | %-16s | %s\n", name, label(r.st), r.value.c_str(), r.note.c_str());
}

void scan() {
  scanCount++;
  Result rT = checkDS18B20();
  Result rM = checkMoisture();
  Result rP = checkPH();
  Result rN = checkNPK();

  int ok = (rT.st == ST_OK) + (rM.st == ST_OK) + (rP.st == ST_OK) + (rN.st == ST_OK);

  Serial.printf("\n========== AgroMind sensor status  (scan #%d, %.0f s) ==========\n",
                scanCount, millis() / 1000.0);
  Serial.println("| Sensor           | Status    | Reading          | Note");
  Serial.println("|------------------|-----------|------------------|-------------------------------");
  printRow("DS18B20 temp", rT);
  printRow("Soil moisture", rM);
  printRow("pH (PH-4502C)", rP);
  printRow("NPK (RS485)", rN);
  Serial.printf("Result: %d / 4 sensors OK%s\n", ok, ok == 4 ? "  -> READY FOR TESTING" : "");
}

// ================= Setup / Loop =================
void setup() {
  Serial.begin(115200);
  delay(1500);
  analogReadResolution(12);
  pinMode(PIN_RS485_DE, OUTPUT);
  digitalWrite(PIN_RS485_DE, LOW);
  Serial.println("\n=== AgroMind Sensor Status Tester ===");
  Serial.println("Auto scan every 5 s.  Commands: s = scan now, p = pause/resume");
  scan();
  lastScan = millis();
}

void loop() {
  if (Serial.available()) {
    String cmd = Serial.readStringUntil('\n');
    cmd.trim(); cmd.toLowerCase();
    if (cmd == "s") { scan(); lastScan = millis(); }
    else if (cmd == "p") { paused = !paused; Serial.println(paused ? "Auto scan paused" : "Auto scan resumed"); }
  }
  if (!paused && millis() - lastScan >= 5000) {
    scan();
    lastScan = millis();
  }
}
