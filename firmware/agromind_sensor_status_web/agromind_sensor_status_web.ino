/*
  AgroMind - Sensor Status Tester + Web Dashboard
  Checks if each sensor is connected and responding every 5 seconds.
  Shows the result in the Serial Monitor AND on a web page.

  WEBSITE:
    1. Upload, then on your phone/laptop connect to Wi-Fi "AgroMind-Tester"
       (password: agromind123)
    2. Open a browser and go to  http://192.168.4.1
    The page refreshes by itself every 2 seconds. No internet needed.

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
#include <WiFi.h>
#include <WebServer.h>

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

// ---------- Wi-Fi access point ----------
const char *AP_SSID = "AgroMind-Tester";
const char *AP_PASS = "agromind123";      // at least 8 characters
WebServer server(80);

// Latest results, served to the web page
Result lastT, lastM, lastP, lastN;
bool haveResults = false;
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
  lastT = rT; lastM = rM; lastP = rP; lastN = rN; haveResults = true;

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


// ================= Web dashboard =================
const char PAGE[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>AgroMind Sensor Status</title>
<style>
:root{--bg:#f4f6f1;--card:#fff;--ink:#1f2a1c;--muted:#6b7566;--ok:#2f7d32;--okbg:#e5f3e5;--chk:#a86400;--chkbg:#fdf1dc;--bad:#b3261e;--badbg:#fbe5e3;--line:#dfe4da}
@media(prefers-color-scheme:dark){:root{--bg:#141813;--card:#1e241c;--ink:#e8ede4;--muted:#9aa594;--okbg:#1f3a20;--ok:#8fd694;--chkbg:#3d2d10;--chk:#f3c26b;--badbg:#45201d;--bad:#f2a49c;--line:#2e362b}}
*{box-sizing:border-box}body{margin:0;font-family:system-ui,-apple-system,Segoe UI,Roboto,sans-serif;background:var(--bg);color:var(--ink)}
header{padding:20px 16px 8px;max-width:760px;margin:auto}
h1{font-size:22px;margin:0 0 4px;font-weight:600}.sub{color:var(--muted);font-size:14px}
.sum{max-width:760px;margin:12px auto;padding:0 16px}
.bar{border-radius:12px;padding:14px 16px;font-weight:600;font-size:16px;background:var(--card);border:1px solid var(--line)}
.bar.ready{background:var(--okbg);color:var(--ok);border-color:transparent}
.grid{max-width:760px;margin:0 auto;padding:0 16px 24px;display:grid;grid-template-columns:repeat(auto-fit,minmax(320px,1fr));gap:12px}
.card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:14px 16px}
.top{display:flex;justify-content:space-between;align-items:center;gap:8px}
.name{font-weight:600;font-size:16px}.pin{color:var(--muted);font-size:12px;margin-top:2px}
.badge{font-size:12px;font-weight:700;padding:4px 10px;border-radius:999px;white-space:nowrap}
.OK{background:var(--okbg);color:var(--ok)}.CHECK{background:var(--chkbg);color:var(--chk)}.FAIL{background:var(--badbg);color:var(--bad)}
.val{font-size:26px;font-weight:600;margin:10px 0 4px;font-variant-numeric:tabular-nums}
.note{font-size:14px;color:var(--muted);line-height:1.4}
footer{max-width:760px;margin:0 auto;padding:0 16px 24px;color:var(--muted);font-size:13px;display:flex;justify-content:space-between;align-items:center;gap:8px;flex-wrap:wrap}
button{font:inherit;font-size:14px;padding:8px 14px;border-radius:8px;border:1px solid var(--line);background:var(--card);color:var(--ink);cursor:pointer}
.dot{display:inline-block;width:8px;height:8px;border-radius:50%;background:var(--bad);margin-right:6px}.dot.on{background:var(--ok)}
</style></head><body>
<header><h1>AgroMind sensor status</h1><div class="sub">ESP32-S3 sensor tester &middot; Mestiso 20 soil assessment</div></header>
<div class="sum"><div id="sum" class="bar">Connecting to ESP32...</div></div>
<div class="grid" id="grid"></div>
<footer><span><span id="dot" class="dot"></span><span id="info">Waiting for data</span></span>
<span><button onclick="scanNow()">Scan now</button> <button id="pb" onclick="togglePause()">Pause</button></span></footer>
<script>
const META={temp:["DS18B20 temperature","GPIO 5 · 3.3V · 4.7k pull-up"],moist:["Capacitive soil moisture","GPIO 1 · 3.3V"],ph:["pH (PH-4502C)","GPIO 2 via 10k/20k divider · 5V"],npk:["NPK (RS485 Modbus)","GPIO 17/18, DE+RE GPIO 4 · 5V"]};
const TXT={OK:"OK",CHECK:"CHECK",FAIL:"NOT FOUND"};
function esc(s){return String(s).replace(/[&<>"]/g,c=>({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;"}[c]))}
function render(d){
  const g=document.getElementById('grid');g.innerHTML='';
  for(const k of ["temp","moist","ph","npk"]){const s=d.sensors[k];
    g.insertAdjacentHTML('beforeend',`<div class="card"><div class="top"><div><div class="name">${META[k][0]}</div><div class="pin">${META[k][1]}</div></div><span class="badge ${s.status}">${TXT[s.status]}</span></div><div class="val">${esc(s.value)}</div><div class="note">${esc(s.note)}</div></div>`);}
  const sum=document.getElementById('sum');
  sum.textContent=d.ok+' / 4 sensors OK'+(d.ok==4?' — ready for testing':'');
  sum.className='bar'+(d.ok==4?' ready':'');
  document.getElementById('info').textContent='Scan #'+d.scan+' · uptime '+d.uptime+' s'+(d.paused?' · paused':'');
  document.getElementById('pb').textContent=d.paused?'Resume':'Pause';
}
async function load(){
  try{const r=await fetch('/status',{cache:'no-store'});const d=await r.json();
    document.getElementById('dot').className='dot on';if(d.ready)render(d);}
  catch(e){document.getElementById('dot').className='dot';document.getElementById('info').textContent='Lost connection to ESP32 — check Wi-Fi';}
}
async function scanNow(){document.getElementById('sum').textContent='Scanning...';await fetch('/scan');load();}
async function togglePause(){await fetch('/pause');load();}
load();setInterval(load,2000);
</script></body></html>)rawliteral";

const char *stKey(Status s) { return s == ST_OK ? "OK" : (s == ST_CHECK ? "CHECK" : "FAIL"); }

String jsonEsc(const String &s) {
  String o;
  for (unsigned i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if (c >= 32) o += c;
  }
  return o;
}

String sensorJson(const char *key, const Result &r) {
  return String("\"") + key + "\":{\"status\":\"" + stKey(r.st) + "\",\"value\":\"" +
         jsonEsc(r.value) + "\",\"note\":\"" + jsonEsc(r.note) + "\"}";
}

void handleRoot() { server.send_P(200, "text/html", PAGE); }

void handleStatus() {
  int ok = 0;
  String j = "{\"ready\":" + String(haveResults ? "true" : "false");
  if (haveResults) {
    ok = (lastT.st == ST_OK) + (lastM.st == ST_OK) + (lastP.st == ST_OK) + (lastN.st == ST_OK);
    j += ",\"sensors\":{" + sensorJson("temp", lastT) + "," + sensorJson("moist", lastM) + "," +
         sensorJson("ph", lastP) + "," + sensorJson("npk", lastN) + "}";
  }
  j += ",\"ok\":" + String(ok) + ",\"scan\":" + String(scanCount) +
       ",\"uptime\":" + String(millis() / 1000) + ",\"paused\":" + String(paused ? "true" : "false") + "}";
  server.send(200, "application/json", j);
}

void handleScan() { scan(); lastScan = millis(); server.send(200, "text/plain", "ok"); }
void handlePause() { paused = !paused; server.send(200, "text/plain", paused ? "paused" : "running"); }

void startWeb() {
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);
  server.on("/", handleRoot);
  server.on("/status", handleStatus);
  server.on("/scan", handleScan);
  server.on("/pause", handlePause);
  server.begin();
  Serial.printf("Website ready: connect to Wi-Fi \"%s\" (password %s), open http://%s\n",
                AP_SSID, AP_PASS, WiFi.softAPIP().toString().c_str());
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
  startWeb();
  scan();
  lastScan = millis();
}

void loop() {
  server.handleClient();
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
