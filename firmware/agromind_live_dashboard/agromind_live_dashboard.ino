/*
  AgroMind - Live Testing Dashboard (ESP32-S3)
  Reads all 4 sensors continuously and shows them live on a web page
  hosted by the ESP32 itself (no internet needed).

  HOW TO OPEN THE DASHBOARD
    1. Upload this sketch.
    2. On your phone (or laptop) connect to Wi-Fi  "AgroMind-Tester"
       password: agromind123
    3. Open a browser and go to  http://192.168.4.1

  WHAT THE PAGE DOES
    - Live value + chart for temperature, moisture, pH and NPK (updates every 1 s)
    - Moisture calibration: Record DRY / Record WET (averages 10 readings, saved on the ESP32)
    - pH calibration: Record 4.01 / 6.86 / 9.18 buffers (saved on the ESP32)
    - Test log with sample labels, downloadable as CSV
    Calibration is stored in flash, so it survives reset and power-off.

  Board: ESP32S3 Dev Module | Flash 16MB | PSRAM: OPI PSRAM
  USB CDC On Boot: Disabled (USB cable on the COM/UART port)
  Serial Monitor: 115200 baud, "New Line"   (commands: p = pause/resume, s = print now)
  Libraries: OneWire, DallasTemperature

  Wiring:
    DS18B20   DATA -> GPIO 5 (4.7k to 3V3)
    Moisture  AOUT -> GPIO 1 (VCC 3V3)
    PH-4502C  Po -> 10k -> GPIO 2 -> 20k -> GND (V+ 5V)
    MAX3485   RO -> GPIO 18, DI -> GPIO 17, DE+RE -> GPIO 4
    NPK       A/B -> MAX3485 A/B, power 5V
*/

#include <OneWire.h>
#include <DallasTemperature.h>
#include <math.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>

enum Status { ST_OK, ST_CHECK, ST_FAIL };

// ---------- Pins ----------
const int PIN_DS18B20  = 5;
const int PIN_MOISTURE = 1;
const int PIN_PH       = 2;
const int PIN_RS485_RX = 18;
const int PIN_RS485_TX = 17;
const int PIN_RS485_DE = 4;

const float PH_DIVIDER = 1.5f;        // 10k + 20k divider
const uint8_t  NPK_ADDR = 1;
const uint16_t NPK_REG  = 0x001E;     // N, P, K registers

const char *AP_SSID = "AgroMind-Tester";
const char *AP_PASS = "agromind123";

OneWire oneWire(PIN_DS18B20);
DallasTemperature ds(&oneWire);
WebServer server(80);
Preferences prefs;

// ---------- Live readings ----------
Status tSt = ST_FAIL, mSt = ST_FAIL, pSt = ST_FAIL, nSt = ST_FAIL;
float tempC = NAN; int tCount = 0;
float mMv = NAN, mSd = 0;
float poMv = NAN, poSd = 0;
int nN = -1, nP = -1, nK = -1;
String tNote = "Starting...", mNote = "Starting...", pNote = "Starting...", nNote = "Starting...";
uint32_t npkBaud = 9600;
unsigned long readCount = 0;
bool paused = false;
unsigned long lastFast = 0, lastNpk = 0, lastPrint = 0;

// ---------- Calibration (NAN = not set) ----------
float calDry = NAN, calWet = NAN;               // moisture, mV
float cal401 = NAN, cal686 = NAN, cal918 = NAN; // pH buffers, Po mV

// ================= Helpers =================
void sampleMv(int pin, int n, float &mean, float &sd) {
  float s = 0, s2 = 0;
  for (int i = 0; i < n; i++) {
    float v = analogReadMilliVolts(pin);
    s += v; s2 += v * v;
    delay(3);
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
const char *stKey(Status s) { return s == ST_OK ? "OK" : (s == ST_CHECK ? "CHECK" : "FAIL"); }

float moisturePct(float mv) {
  if (isnan(mv) || isnan(calDry) || isnan(calWet) || calDry - calWet < 100) return NAN;
  float p = (calDry - mv) / (calDry - calWet) * 100.0f;
  if (p < 0) p = 0;
  if (p > 100) p = 100;
  return p;
}

// Least-squares line through the recorded buffers: pH = a + b * mV
bool phFit(float &a, float &b) {
  const float xs[3] = { cal401, cal686, cal918 };
  const float ys[3] = { 4.01f, 6.86f, 9.18f };
  int n = 0; float sx = 0, sy = 0, sxx = 0, sxy = 0;
  for (int i = 0; i < 3; i++) {
    if (isnan(xs[i])) continue;
    n++; sx += xs[i]; sy += ys[i]; sxx += xs[i] * xs[i]; sxy += xs[i] * ys[i];
  }
  if (n < 2) return false;
  float den = n * sxx - sx * sx;
  if (fabsf(den) < 1e-3f) return false;
  b = (n * sxy - sx * sy) / den;
  a = (sy - b * sx) / n;
  return b != 0;
}

float phValue(float mv) {
  float a, b;
  if (isnan(mv) || !phFit(a, b)) return NAN;
  return a + b * mv;
}

// ================= DS18B20 (non-blocking) =================
void readTemp() {
  if (tCount == 0) {
    ds.begin();
    tCount = ds.getDeviceCount();
    if (tCount == 0) {
      tSt = ST_FAIL; tempC = NAN;
      tNote = "No device. Check DATA->GPIO5, 4.7k to 3V3, power";
      return;
    }
    ds.setResolution(12);
    ds.setWaitForConversion(false);
    ds.requestTemperatures();
    tSt = ST_CHECK; tNote = "Found, first reading in 1 s";
    return;
  }
  float t = ds.getTempCByIndex(0);
  ds.requestTemperatures();          // start the next conversion
  if (t == DEVICE_DISCONNECTED_C) {
    tSt = ST_FAIL; tempC = NAN; tCount = 0;
    tNote = "Lost contact. Check wires and 4.7k pull-up";
  } else if (t == 85.0f) {
    tSt = ST_CHECK; tempC = t; tNote = "Power-on default value. Check power wire on 3V3";
  } else if (t < -10 || t > 60) {
    tSt = ST_CHECK; tempC = t; tNote = "Out of normal range";
  } else {
    tSt = ST_OK; tempC = t; tNote = String(tCount) + " probe(s) on the bus";
  }
}

// ================= Moisture =================
void readMoisture() {
  float mean, sd;
  sampleMv(PIN_MOISTURE, 30, mean, sd);
  mMv = mean; mSd = sd;
  if (mean < 150) {
    mSt = ST_FAIL; mNote = "No signal. Check VCC 3V3 and AOUT->GPIO1";
  } else if (sd > 120) {
    mSt = ST_FAIL; mNote = "Unstable (floating pin?). Check AOUT wire";
  } else if (mean > 3000) {
    mSt = ST_CHECK; mNote = "Too high. Is VCC on 5V? Use 3V3";
  } else {
    mSt = ST_OK;
    mNote = mean > 2000 ? "Dry / in air" : (mean < 1500 ? "Wet / in water or soil" : "Moist");
  }
}

// ================= pH =================
void readPH() {
  float mean, sd;
  sampleMv(PIN_PH, 30, mean, sd);
  poMv = mean * PH_DIVIDER; poSd = sd * PH_DIVIDER;
  if (poMv < 200) {
    pSt = ST_FAIL; pNote = "No signal. Check V+ 5V, Po->10k->GPIO2, 20k to GND";
  } else if (poMv > 4800) {
    pSt = ST_CHECK; pNote = "Saturated. Adjust offset pot / check probe";
  } else if (poSd > 150) {
    pSt = ST_CHECK; pNote = "Noisy. Check BNC probe and common GND";
  } else if (poMv < 1000 || poMv > 4000) {
    pSt = ST_CHECK; pNote = "Board OK but far from 2.5 V. Adjust offset pot";
  } else {
    pSt = ST_OK;
    float a, b;
    pNote = phFit(a, b) ? "Calibrated" : "Not calibrated yet (BNC shorted should read 2.50 V)";
  }
}

// ================= NPK (RS485 Modbus) =================
uint16_t crc16(const uint8_t *buf, int len) {
  uint16_t crc = 0xFFFF;
  for (int pos = 0; pos < len; pos++) {
    crc ^= buf[pos];
    for (int i = 0; i < 8; i++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
  }
  return crc;
}

// 2 = valid reply, 1 = bytes but invalid, 0 = nothing
int npkTry(uint32_t baud, uint16_t *out) {
  Serial1.end();
  Serial1.begin(baud, SERIAL_8N1, PIN_RS485_RX, PIN_RS485_TX);
  delay(10);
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
  while (millis() - t0 < 400 && n < 11) {
    if (Serial1.available()) resp[n++] = Serial1.read();
  }
  if (n == 0) return 0;
  if (n < 11 || resp[0] != NPK_ADDR || resp[1] != 0x03 || resp[2] != 6) return 1;
  uint16_t rc = crc16(resp, 9);
  if ((rc & 0xFF) != resp[9] || (rc >> 8) != resp[10]) return 1;
  for (int i = 0; i < 3; i++) out[i] = (resp[3 + 2 * i] << 8) | resp[4 + 2 * i];
  return 2;
}

void readNPK() {
  uint16_t v[3];
  uint32_t bauds[2] = { npkBaud, (uint32_t)(npkBaud == 9600 ? 4800 : 9600) };
  bool garbled = false;
  for (int b = 0; b < 2; b++) {
    int res = npkTry(bauds[b], v);
    if (res == 2) {
      npkBaud = bauds[b];
      nSt = ST_OK; nN = v[0]; nP = v[1]; nK = v[2];
      nNote = "Modbus reply at " + String(npkBaud) + " baud, addr " + String(NPK_ADDR);
      return;
    }
    if (res == 1) garbled = true;
  }
  nN = nP = nK = -1;
  if (garbled) { nSt = ST_CHECK; nNote = "Bytes received but invalid. Swap A/B or check baud"; }
  else { nSt = ST_FAIL; nNote = "No reply at 9600/4800. Check 5V, GND, RO/DI/DE+RE, A/B"; }
}

// ================= Serial Monitor table =================
void printRow(const char *name, Status s, const String &val, const String &note) {
  Serial.printf("| %-16s | %s | %-22s | %s\n", name, label(s), val.c_str(), note.c_str());
}

void printTable() {
  int ok = (tSt == ST_OK) + (mSt == ST_OK) + (pSt == ST_OK) + (nSt == ST_OK);
  String tv = isnan(tempC) ? String("-") : String(tempC, 2) + " C";
  String mv = isnan(mMv) ? String("-") : String(mMv, 0) + " mV";
  float mp = moisturePct(mMv);
  if (!isnan(mp)) mv += " (" + String(mp, 1) + "%)";
  String pv = isnan(poMv) ? String("-") : String("Po ") + String(poMv / 1000.0f, 2) + " V";
  float ph = phValue(poMv);
  if (!isnan(ph)) pv += " pH " + String(ph, 2);
  String nv = nN < 0 ? String("-") : String("N") + String(nN) + " P" + String(nP) + " K" + String(nK);

  Serial.printf("\n===== AgroMind live (reading #%lu, %lu s) =====  dashboard: http://192.168.4.1\n",
                readCount, millis() / 1000);
  printRow("DS18B20 temp", tSt, tv, tNote);
  printRow("Soil moisture", mSt, mv, mNote);
  printRow("pH (PH-4502C)", pSt, pv, pNote);
  printRow("NPK (RS485)", nSt, nv, nNote);
  Serial.printf("Result: %d / 4 sensors OK\n", ok);
}

// ================= Web page =================
const char PAGE[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>AgroMind Live Testing</title>
<style>
:root{--bg:#f3f5ef;--card:#fff;--ink:#1d2619;--mut:#677161;--line:#dde3d6;--ok:#2e7d32;--okb:#e3f2e3;--chk:#9a5b00;--chkb:#fdf0d8;--bad:#b3261e;--badb:#fbe4e1;--acc:#2f6f4f;--s1:#2f6f4f;--s2:#b5651d;--s3:#3b6ea8}
@media(prefers-color-scheme:dark){:root{--bg:#121611;--card:#1b2119;--ink:#e6ebe2;--mut:#98a291;--line:#2c3429;--okb:#1d361e;--ok:#8fd694;--chkb:#3a2b10;--chk:#f0c26a;--badb:#43201c;--bad:#f0a39a;--acc:#7cc59c;--s1:#7cc59c;--s2:#e3a15f;--s3:#8fb4e6}}
*{box-sizing:border-box}body{margin:0;font-family:system-ui,-apple-system,"Segoe UI",Roboto,sans-serif;background:var(--bg);color:var(--ink)}
.wrap{max-width:1100px;margin:auto;padding:16px}
header{display:flex;justify-content:space-between;align-items:flex-end;gap:12px;flex-wrap:wrap;margin-bottom:12px}
h1{font-size:22px;margin:0;font-weight:650}h2{font-size:16px;margin:0 0 10px;font-weight:650}
.sub{color:var(--mut);font-size:13px;margin-top:2px}
.conn{font-size:13px;color:var(--mut);display:flex;align-items:center;gap:8px;flex-wrap:wrap}
.dot{width:9px;height:9px;border-radius:50%;background:var(--bad)}.dot.on{background:var(--ok)}
.sum{border-radius:12px;padding:12px 16px;font-weight:600;background:var(--card);border:1px solid var(--line);margin-bottom:12px}
.sum.ready{background:var(--okb);color:var(--ok);border-color:transparent}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(250px,1fr));gap:12px}
.card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:14px}
.top{display:flex;justify-content:space-between;align-items:flex-start;gap:8px}
.name{font-weight:600}.pin{font-size:12px;color:var(--mut)}
.b{font-size:11px;font-weight:700;padding:3px 9px;border-radius:999px;white-space:nowrap}
.OK{background:var(--okb);color:var(--ok)}.CHECK{background:var(--chkb);color:var(--chk)}.FAIL{background:var(--badb);color:var(--bad)}
.big{font-size:30px;font-weight:650;margin:8px 0 0;font-variant-numeric:tabular-nums;line-height:1.15}
.big small{font-size:14px;color:var(--mut);font-weight:500}
.sec{font-size:15px;margin-top:2px;font-variant-numeric:tabular-nums;min-height:20px}
canvas{width:100%;height:70px;display:block;margin:8px 0 6px}
.st{display:grid;grid-template-columns:repeat(4,1fr);font-size:12px;color:var(--mut);gap:4px;font-variant-numeric:tabular-nums}
.st b{display:block;color:var(--ink);font-size:13px;font-weight:600}
.note{font-size:13px;color:var(--mut);margin-top:8px;line-height:1.35}
.two{display:grid;grid-template-columns:repeat(auto-fit,minmax(320px,1fr));gap:12px;margin-top:12px}
button,input{font:inherit;font-size:14px;border-radius:8px;border:1px solid var(--line);background:var(--card);color:var(--ink);padding:8px 12px}
button{cursor:pointer}button.p{background:var(--acc);color:#fff;border-color:transparent}
@media(prefers-color-scheme:dark){button.p{color:#0f1a12}}
button:disabled{opacity:.45;cursor:default}
.row{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin:10px 0}
.kv{font-size:14px;font-variant-numeric:tabular-nums;line-height:1.8}.kv span{color:var(--mut)}
.msg{font-size:13px;color:var(--mut);min-height:18px;line-height:1.4}.warn{color:var(--chk)}
table{width:100%;border-collapse:collapse;font-size:13px;font-variant-numeric:tabular-nums}
th,td{text-align:right;padding:6px 8px;border-bottom:1px solid var(--line);white-space:nowrap}
th:nth-child(-n+2),td:nth-child(-n+2){text-align:left}th{color:var(--mut);font-weight:600}
.tw{overflow-x:auto}
.leg{font-size:12px;color:var(--mut);display:flex;gap:12px;margin-top:2px}.leg i{display:inline-block;width:12px;height:3px;border-radius:2px;vertical-align:middle;margin-right:4px}
</style></head><body><div class="wrap">
<header><div><h1>AgroMind live testing</h1><div class="sub">ESP32-S3 &middot; readings every 1 s (NPK every 3 s)</div></div>
<div class="conn"><span id="dot" class="dot"></span><span id="info">Connecting&hellip;</span><button id="pb" onclick="togglePause()">Pause</button></div></header>
<div id="sum" class="sum">Waiting for first reading&hellip;</div>

<div class="grid">
<div class="card"><div class="top"><div><div class="name">Temperature</div><div class="pin">DS18B20 &middot; GPIO 5</div></div><span id="b_temp" class="b FAIL">&ndash;</span></div>
<div class="big" id="v_temp">&ndash;</div><div class="sec" id="s_temp"></div><canvas id="c_temp"></canvas><div class="st" id="t_temp"></div><div class="note" id="n_temp"></div></div>

<div class="card"><div class="top"><div><div class="name">Soil moisture</div><div class="pin">Capacitive v2.0 &middot; GPIO 1</div></div><span id="b_moist" class="b FAIL">&ndash;</span></div>
<div class="big" id="v_moist">&ndash;</div><div class="sec" id="s_moist"></div><canvas id="c_moist"></canvas><div class="st" id="t_moist"></div><div class="note" id="n_moist"></div></div>

<div class="card"><div class="top"><div><div class="name">pH</div><div class="pin">PH-4502C &middot; GPIO 2 (10k/20k)</div></div><span id="b_ph" class="b FAIL">&ndash;</span></div>
<div class="big" id="v_ph">&ndash;</div><div class="sec" id="s_ph"></div><canvas id="c_ph"></canvas><div class="st" id="t_ph"></div><div class="note" id="n_ph"></div></div>

<div class="card"><div class="top"><div><div class="name">NPK</div><div class="pin">RS485 Modbus &middot; GPIO 17/18/4</div></div><span id="b_npk" class="b FAIL">&ndash;</span></div>
<div class="big" id="v_npk">&ndash;</div><div class="sec" id="s_npk"></div><canvas id="c_npk"></canvas>
<div class="leg"><span><i style="background:var(--s1)"></i>N</span><span><i style="background:var(--s2)"></i>P</span><span><i style="background:var(--s3)"></i>K</span></div><div class="note" id="n_npk"></div></div>
</div>

<div class="two">
<div class="card"><h2>Moisture calibration</h2>
<div class="kv"><span>Dry (air):</span> <b id="k_dry">not set</b><br><span>Wet (water):</span> <b id="k_wet">not set</b></div>
<div class="row"><button class="p rb" onclick="rec(this.dataset.k)" data-k="dry">Record DRY</button><button class="p rb" onclick="rec(this.dataset.k)" data-k="wet">Record WET</button><button onclick="clr(MK)">Clear</button></div>
<div class="msg" id="m_moist">DRY: wipe the sensor and hold it in the air. WET: dip it in water up to the line. Wait for the chart to go flat, then press Record (takes 10 readings, about 10 s).</div></div>

<div class="card"><h2>pH calibration</h2>
<div class="kv"><span>BNC shorted target:</span> <b>2.500 V</b> &middot; now <b id="k_po">&ndash;</b><br>
<span>Buffer 6.86:</span> <b id="k_p686">not set</b> &middot; <span>4.01:</span> <b id="k_p401">not set</b> &middot; <span>9.18:</span> <b id="k_p918">not set</b><br>
<span>Slope:</span> <b id="k_slope">needs 2 or more buffers</b></div>
<div class="row"><button class="p rb" onclick="rec(this.dataset.k)" data-k="p686">Record 6.86</button><button class="p rb" onclick="rec(this.dataset.k)" data-k="p401">Record 4.01</button><button class="p rb" onclick="rec(this.dataset.k)" data-k="p918">Record 9.18</button><button onclick="clr(PK)">Clear</button></div>
<div class="msg" id="m_ph">Rinse the probe with distilled water before each buffer. Wait about 1 minute until the chart is flat, then press Record.</div></div>
</div>

<div class="card" style="margin-top:12px"><h2>Test log</h2>
<div class="row"><input id="lab" placeholder="Sample label, e.g. Glass 1 - water" style="flex:1;min-width:200px">
<button class="p" id="lg" onclick="toggleLog()">Start logging</button><button onclick="dl()">Download CSV</button><button id="cl" onclick="clearLog()">Clear</button></div>
<div class="msg" id="lmsg">Logging adds one row per reading. Download the CSV before closing this page.</div>
<div class="tw"><table><thead><tr><th>Time</th><th>Label</th><th>Temp &deg;C</th><th>Moist mV</th><th>Moist %</th><th>pH Po V</th><th>pH</th><th>N</th><th>P</th><th>K</th></tr></thead><tbody id="lb"></tbody></table></div></div>
</div>
<script>
const MAX=120,H={temp:[],moist:[],ph:[],n:[],p:[],k:[]};let last=-1,D=null,REC=null,LOG=[],logging=false,busy=false,clrArm=0;
const $=id=>document.getElementById(id);
const f=(v,d)=>v==null||isNaN(v)?"–":Number(v).toFixed(d);
const esc=s=>String(s).replace(/[&<>\x22]/g,c=>({"&":"&amp;","<":"&lt;",">":"&gt;","\x22":"&quot;"}[c]));
const MK=["dry","wet"],PK=["p401","p686","p918"];const TX={OK:"OK",CHECK:"CHECK",FAIL:"NOT FOUND"};
const NM={dry:"DRY",wet:"WET",p401:"pH 4.01",p686:"pH 6.86",p918:"pH 9.18"};
function push(a,v){a.push(v);if(a.length>MAX)a.shift()}
function stats(a){const x=a.slice(-10).filter(v=>v!=null);if(!x.length)return null;const m=x.reduce((s,v)=>s+v,0)/x.length;
 const sd=Math.sqrt(x.reduce((s,v)=>s+(v-m)*(v-m),0)/x.length);return{m,sd,min:Math.min(...x),max:Math.max(...x)}}
function stRow(id,a,d){const s=stats(a);$(id).innerHTML=s?`<div>Avg (10)<b>${f(s.m,d)}</b></div><div>SD<b>${f(s.sd,d)}</b></div><div>Min<b>${f(s.min,d)}</b></div><div>Max<b>${f(s.max,d)}</b></div>`:""}
function css(n){return getComputedStyle(document.documentElement).getPropertyValue(n).trim()}
function spark(id,series){const c=$(id),r=window.devicePixelRatio||1,w=c.clientWidth,h=c.clientHeight;c.width=w*r;c.height=h*r;
 const g=c.getContext("2d");g.scale(r,r);g.clearRect(0,0,w,h);let lo=Infinity,hi=-Infinity;
 series.forEach(s=>s.d.forEach(v=>{if(v!=null){lo=Math.min(lo,v);hi=Math.max(hi,v)}}));if(lo===Infinity)return;
 if(hi-lo<1e-6){hi+=1;lo-=1}const pd=(hi-lo)*.12;lo-=pd;hi+=pd;
 g.strokeStyle=css("--line");g.lineWidth=1;g.beginPath();g.moveTo(0,h-.5);g.lineTo(w,h-.5);g.stroke();
 series.forEach(s=>{g.strokeStyle=css(s.c);g.lineWidth=2;g.lineJoin="round";g.beginPath();let on=false;
  s.d.forEach((v,i)=>{if(v==null){on=false;return}const x=i*(w/(MAX-1)),y=h-3-((v-lo)/(hi-lo))*(h-6);on?g.lineTo(x,y):g.moveTo(x,y);on=true});g.stroke()})}
function redraw(){spark("c_temp",[{d:H.temp,c:"--s1"}]);spark("c_moist",[{d:H.moist,c:"--s1"}]);spark("c_ph",[{d:H.ph,c:"--s1"}]);
 spark("c_npk",[{d:H.n,c:"--s1"},{d:H.p,c:"--s2"},{d:H.k,c:"--s3"}]);stRow("t_temp",H.temp,2);stRow("t_moist",H.moist,0);stRow("t_ph",H.ph,3)}
function badge(k,st){const b=$("b_"+k);b.className="b "+st;b.textContent=TX[st]||st}
function upd(d){D=d;
 badge("temp",d.temp.st);$("v_temp").innerHTML=d.temp.c==null?"–":f(d.temp.c,2)+" <small>&deg;C</small>";$("n_temp").textContent=d.temp.note;
 badge("moist",d.moist.st);$("v_moist").innerHTML=d.moist.mv==null?"–":f(d.moist.mv,0)+" <small>mV</small>";
 $("s_moist").textContent=d.moist.pct==null?"Moisture %: record DRY and WET below":"Moisture: "+f(d.moist.pct,1)+" %";$("n_moist").textContent=d.moist.note;
 badge("ph",d.ph.st);$("v_ph").innerHTML=d.ph.po==null?"–":f(d.ph.po/1000,3)+" <small>V at Po</small>";
 $("s_ph").textContent=d.ph.ph==null?"pH: record buffers below":"pH "+f(d.ph.ph,2);$("n_ph").textContent=d.ph.note;
 badge("npk",d.npk.st);$("v_npk").innerHTML=d.npk.n==null?"–":`${d.npk.n} <small>N</small> &middot; ${d.npk.p} <small>P</small> &middot; ${d.npk.k} <small>K</small>`;
 $("s_npk").textContent="mg/kg (raw) · "+d.npk.baud+" baud";$("n_npk").textContent=d.npk.note;
 const ok=["temp","moist","ph","npk"].filter(k=>d[k].st=="OK").length,s=$("sum");
 s.textContent=ok+" / 4 sensors OK"+(ok==4?" — ready for testing":"");s.className="sum"+(ok==4?" ready":"");
 $("info").textContent="Reading #"+d.n+" · uptime "+d.up+" s"+(d.paused?" · PAUSED":"");$("pb").textContent=d.paused?"Resume":"Pause";
 const c=d.cal;["dry","wet","p401","p686","p918"].forEach(k=>$("k_"+k).textContent=c[k]==null?"not set":f(c[k],0)+" mV"+(k[0]=="p"?" ("+f(c[k]/1000,3)+" V)":""));
 $("k_po").textContent=d.ph.po==null?"–":f(d.ph.po/1000,3)+" V";$("k_slope").textContent=c.slope==null?"needs 2 or more buffers":f(c.slope,1)+" mV per pH unit";
 if(!REC&&c.dry!=null&&c.wet!=null&&c.wet>=c.dry-100){$("m_moist").innerHTML="<span class=warn>WET must be clearly lower than DRY. Check the sensor was in water, then record WET again.</span>"}
 if(d.n!==last){last=d.n;push(H.temp,d.temp.c);push(H.moist,d.moist.mv);push(H.ph,d.ph.po==null?null:d.ph.po/1000);
  push(H.n,d.npk.n);push(H.p,d.npk.p);push(H.k,d.npk.k);redraw();recTick(d);logTick(d)}}
const mid=k=>(k=="dry"||k=="wet")?"m_moist":"m_ph";
function setBtns(dis){document.querySelectorAll(".rb").forEach(b=>b.disabled=dis)}
function rec(k){if(REC)return;REC={k,v:[]};setBtns(true);$(mid(k)).textContent="Recording "+NM[k]+"… 0/10. Keep the sensor still."}
function recTick(d){if(!REC)return;const v=(REC.k=="dry"||REC.k=="wet")?d.moist.mv:d.ph.po;if(v!=null)REC.v.push(v);
 const k=REC.k,n=REC.v.length;$(mid(k)).textContent="Recording "+NM[k]+"… "+n+"/10. Keep the sensor still.";if(n<10)return;
 const m=REC.v.reduce((s,x)=>s+x,0)/n,sd=Math.sqrt(REC.v.reduce((s,x)=>s+(x-m)*(x-m),0)/n);REC=null;setBtns(false);
 fetch("/setcal?k="+k+"&v="+m.toFixed(1)).then(r=>{if(!r.ok)throw 0;$(mid(k)).innerHTML="Saved "+NM[k]+": <b>"+m.toFixed(0)+" mV</b> (SD "+sd.toFixed(1)+" mV, 10 readings)."+
  (sd>30?" <span class=warn>The reading was still moving. Wait until the chart is flat and record again.</span>":"");poll()})
 .catch(()=>{$(mid(k)).innerHTML="<span class=warn>Could not save. Check the Wi-Fi connection and try again.</span>"})}
function clr(keys){Promise.all(keys.map(k=>fetch("/setcal?k="+k+"&v=clear"))).then(poll)}
function toggleLog(){logging=!logging;$("lg").textContent=logging?"Stop logging":"Start logging";$("lg").className=logging?"":"p"}
function logTick(d){if(!logging)return;LOG.push({t:new Date().toLocaleTimeString(),l:$("lab").value.trim(),tc:d.temp.c,mv:d.moist.mv,mp:d.moist.pct,
 po:d.ph.po==null?null:d.ph.po/1000,ph:d.ph.ph,n:d.npk.n,p:d.npk.p,k:d.npk.k});drawLog()}
function drawLog(){$("lmsg").textContent=LOG.length+" rows logged"+(logging?" (logging…)":"")+". Download the CSV before closing this page.";
 $("lb").innerHTML=LOG.slice(-15).reverse().map(x=>`<tr><td>${x.t}</td><td>${esc(x.l)}</td><td>${f(x.tc,2)}</td><td>${f(x.mv,0)}</td><td>${f(x.mp,1)}</td><td>${f(x.po,3)}</td><td>${f(x.ph,2)}</td><td>${x.n??"–"}</td><td>${x.p??"–"}</td><td>${x.k??"–"}</td></tr>`).join("")}
function clearLog(){if(Date.now()-clrArm>3000){clrArm=Date.now();$("cl").textContent="Tap again to clear";setTimeout(()=>$("cl").textContent="Clear",3000);return}
 LOG=[];clrArm=0;$("cl").textContent="Clear";drawLog()}
function dl(){if(!LOG.length){$("lmsg").textContent="Nothing logged yet. Press Start logging first.";return}
 const q=s=>"\x22"+String(s).replace(/\x22/g,"\x22\x22")+"\x22",e=(v,d)=>v==null?"":Number(v).toFixed(d);
 const rows=LOG.map(x=>[x.t,q(x.l),e(x.tc,2),e(x.mv,0),e(x.mp,1),e(x.po,3),e(x.ph,2),x.n??"",x.p??"",x.k??""].join(","));
 const b=new Blob(["time,label,temp_c,moist_mv,moist_pct,ph_po_v,ph,n,p,k\n"+rows.join("\n")],{type:"text/csv"});
 const a=document.createElement("a");a.href=URL.createObjectURL(b);a.download="agromind_log.csv";document.body.appendChild(a);a.click();a.remove()}
async function poll(){if(busy)return;busy=true;try{const r=await fetch("/data",{cache:"no-store"});upd(await r.json());$("dot").className="dot on"}
 catch(e){$("dot").className="dot";$("info").textContent="No connection. Join Wi-Fi AgroMind-Tester"}busy=false}
async function togglePause(){try{await fetch("/pause")}catch(e){}poll()}
window.addEventListener("resize",redraw);setInterval(poll,1000);poll();
</script></body></html>)HTML";

// ================= Web handlers =================
String jnum(float v, int d) { return isnan(v) ? String("null") : String(v, d); }
String jint(int v) { return v < 0 ? String("null") : String(v); }
String jstr(const String &s) {
  String o = "\"";
  for (unsigned i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if (c >= 32) o += c;
  }
  return o + "\"";
}

void handleRoot() { server.send_P(200, "text/html", PAGE); }

void handleData() {
  float a, b;
  bool fit = phFit(a, b);
  String j;
  j.reserve(1000);
  j = "{\"n\":" + String(readCount) + ",\"up\":" + String(millis() / 1000) +
      ",\"paused\":" + String(paused ? "true" : "false");
  j += ",\"temp\":{\"st\":\"" + String(stKey(tSt)) + "\",\"c\":" + jnum(tempC, 2) + ",\"note\":" + jstr(tNote) + "}";
  j += ",\"moist\":{\"st\":\"" + String(stKey(mSt)) + "\",\"mv\":" + jnum(mMv, 0) + ",\"sd\":" + jnum(mSd, 1) +
       ",\"pct\":" + jnum(moisturePct(mMv), 1) + ",\"note\":" + jstr(mNote) + "}";
  j += ",\"ph\":{\"st\":\"" + String(stKey(pSt)) + "\",\"po\":" + jnum(poMv, 0) + ",\"sd\":" + jnum(poSd, 1) +
       ",\"ph\":" + jnum(phValue(poMv), 2) + ",\"note\":" + jstr(pNote) + "}";
  j += ",\"npk\":{\"st\":\"" + String(stKey(nSt)) + "\",\"n\":" + jint(nN) + ",\"p\":" + jint(nP) + ",\"k\":" + jint(nK) +
       ",\"baud\":" + String(npkBaud) + ",\"note\":" + jstr(nNote) + "}";
  j += ",\"cal\":{\"dry\":" + jnum(calDry, 1) + ",\"wet\":" + jnum(calWet, 1) + ",\"p401\":" + jnum(cal401, 1) +
       ",\"p686\":" + jnum(cal686, 1) + ",\"p918\":" + jnum(cal918, 1) +
       ",\"slope\":" + (fit ? String(1.0f / b, 1) : String("null")) + "}}";
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", j);
}

void handleSetCal() {
  String k = server.arg("k");
  String v = server.arg("v");
  float val = (v.length() == 0 || v == "clear") ? NAN : v.toFloat();
  float *target = nullptr;
  if (k == "dry") target = &calDry;
  else if (k == "wet") target = &calWet;
  else if (k == "p401") target = &cal401;
  else if (k == "p686") target = &cal686;
  else if (k == "p918") target = &cal918;
  if (!target) { server.send(400, "text/plain", "unknown key"); return; }
  *target = val;
  if (isnan(val)) prefs.remove(k.c_str());
  else prefs.putFloat(k.c_str(), val);
  Serial.printf("Calibration %s = %s\n", k.c_str(), isnan(val) ? "cleared" : String(val, 1).c_str());
  server.send(200, "text/plain", "ok");
}

void handlePause() {
  paused = !paused;
  server.send(200, "text/plain", paused ? "paused" : "running");
}

void startWeb() {
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);
  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.on("/setcal", handleSetCal);
  server.on("/pause", handlePause);
  server.begin();
  Serial.printf("Dashboard ready: connect to Wi-Fi \"%s\" (password %s), open http://%s\n",
                AP_SSID, AP_PASS, WiFi.softAPIP().toString().c_str());
}

// ================= Setup / Loop =================
void setup() {
  Serial.begin(115200);
  delay(1500);
  analogReadResolution(12);
  pinMode(PIN_RS485_DE, OUTPUT);
  digitalWrite(PIN_RS485_DE, LOW);

  prefs.begin("agromind", false);
  calDry = prefs.getFloat("dry", NAN);
  calWet = prefs.getFloat("wet", NAN);
  cal401 = prefs.getFloat("p401", NAN);
  cal686 = prefs.getFloat("p686", NAN);
  cal918 = prefs.getFloat("p918", NAN);

  Serial.println("\n=== AgroMind Live Testing Dashboard ===");
  Serial.println("Commands: p = pause/resume, s = print table now");
  startWeb();
  readTemp(); readMoisture(); readPH(); readNPK();
}

void loop() {
  server.handleClient();

  if (Serial.available()) {
    String cmd = Serial.readStringUntil('\n');
    cmd.trim(); cmd.toLowerCase();
    if (cmd == "p") { paused = !paused; Serial.println(paused ? "Paused" : "Resumed"); }
    else if (cmd == "s") printTable();
  }
  if (paused) return;

  unsigned long now = millis();
  if (now - lastFast >= 1000) {
    lastFast = now;
    readTemp(); readMoisture(); readPH();
    readCount++;
  }
  if (now - lastNpk >= 3000) {
    lastNpk = millis();
    readNPK();
  }
  if (now - lastPrint >= 5000) {
    lastPrint = millis();
    printTable();
  }
}
