/*
  =====================================================================
   AgroMind - Logic Test Sketch (v0.1, Dec 2026)
   Sensors -> calibration -> 3 replicates -> rule-based assessment
  =====================================================================
   Files in this sketch folder (open agromind_logic.ino, the rest load as tabs):
     config.h             pins, protocol, CALIBRATION values  <- edit after calibrating
     reference_profile.h  Tables 3-5 values (Mestiso 20 profile)
     sensors.h            drivers, calibration, replicate statistics
     decision_engine.h    rule-based logic (pure, no hardware)
     engine_tests.h       test cases from Tables 3-7 ('test' command)
     output.h             report, JSON line, CSV line

   Board: ESP32S3 Dev Module | Flash 16MB | PSRAM: OPI PSRAM
   USB CDC On Boot: Disabled | Port: COM10
   Libraries: OneWire, DallasTemperature
   Serial Monitor: 115200 baud, "Newline"

   Wiring: same as agromind_sensor_status_web.ino (see config.h)

   QUICK START
     test                run the 27 logic tests (no sensors needed)
     demo                assess a made-up sample (no sensors needed)
     new S01             start a sample record
     water               water pH (probe in water sample), 3 replicates
     soil                soil pH (probe in 1:1 soil:distilled water slurry), 3 replicates
     npk                 moisture + NPK (probes in soil sample), 3 replicates
     assess              rule-based assessment: report + JSON + CSV
     help                all commands
  =====================================================================
*/

#include "config.h"
#include "sensors.h"
#include "decision_engine.h"
#include "reference_profile.h"
#include "engine_tests.h"
#include "output.h"

SampleRecord rec;

// ---------------- serial line input ----------------
char line[64];

// Blocks until a full line arrives. Returns its length.
int readLine(char *buf, int len) {
  int n = 0;
  while (true) {
    if (Serial.available()) {
      char c = Serial.read();
      if (c == '\r') continue;
      if (c == '\n') { buf[n] = 0; return n; }
      if (n < len - 1) buf[n++] = c;
    }
    delay(2);
  }
}

// Non-blocking: returns true when a complete line is ready
bool pollLine(char *buf, int len) {
  static int n = 0;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r') continue;
    if (c == '\n') { buf[n] = 0; n = 0; return true; }
    if (n < len - 1) buf[n++] = c;
  }
  return false;
}

// Prompt and wait for Enter. Returns false if the user typed x (abort).
bool waitEnter(const char *prompt) {
  Serial.printf("  >> %s  [press Enter, or x to cancel]\n", prompt);
  char b[16];
  readLine(b, sizeof b);
  return !(b[0] == 'x' || b[0] == 'X');
}

void printValue(Param p) {
  const Stat &s = rec.val[p];
  if (s.n == 0) { Serial.printf("  %-8s -\n", PARAM_KEYS[p]); return; }
  Serial.printf("  %-8s mean %.2f  SD %.3f  CV %.1f%%  (n=%d)%s\n", PARAM_KEYS[p], s.mean, s.sd,
                s.cv, s.n, srcTag(rec, p));
}

// ---------------- measurement routines ----------------
void measurePh(bool water) {
  Param p = water ? P_WATERPH : P_SOILPH;
  Stat &po = water ? rec.waterPoMv : rec.soilPoMv;
  statReset(rec.val[p]); statReset(po); rec.manual[p] = false;

  Serial.printf("\n--- %s pH, %s: %d replicates ---\n", water ? "WATER" : "SOIL", rec.code, N_REPLICATES);
  Serial.println(water ? "  Put the pH probe and DS18B20 in the WATER sample."
                       : "  Put the pH probe and DS18B20 in the 1:1 soil : distilled water slurry (stirred).");
  if (!PH_CALIBRATED) Serial.println("  NOTE: pH not calibrated yet - values use placeholders in config.h");

  float tSum = 0; int tN = 0;
  for (int i = 0; i < N_REPLICATES; i++) {
    char msg[90];
    snprintf(msg, sizeof msg, i == 0 ? "Replicate %d: probe in sample?"
                                     : "Replicate %d: withdraw, rinse with distilled water, wipe, reinsert.", i + 1);
    if (!waitEnter(msg)) { Serial.println("  Cancelled."); statFinish(rec.val[p]); statFinish(po); return; }
    float t = readTempC();
    if (!isnan(t)) { tSum += t; tN++; }
    Serial.printf("  Temp %.2f C - waiting for a stable reading...\n", t);
    bool unstable; float poMv;
    float ph = readStablePh(t, unstable, poMv);
    if (unstable) { rec.val[p].unstable = true; Serial.println("  ! did not settle - last value used"); }
    statAdd(rec.val[p], ph); statAdd(po, poMv);
    Serial.printf("  Replicate %d = pH %.2f\n", i + 1, ph);
  }
  statFinish(rec.val[p]); statFinish(po);
  float tMean = tN ? tSum / tN : NAN;
  if (water) rec.tempWaterC = tMean; else rec.tempSoilC = tMean;
  printValue(p);
}

void measureNpkMoisture() {
  Param ps[4] = { P_MOIST, P_N, P_P, P_K };
  for (int i = 0; i < 4; i++) { statReset(rec.val[ps[i]]); rec.manual[ps[i]] = false; }
  statReset(rec.moistMv); statReset(rec.nRaw); statReset(rec.pRaw); statReset(rec.kRaw);

  Serial.printf("\n--- MOISTURE + NPK, %s: %d replicates ---\n", rec.code, N_REPLICATES);
  Serial.println("  Insert the moisture sensor and NPK probe in the soil sample in the capsule.");
  for (int i = 0; i < N_REPLICATES; i++) {
    char msg[90];
    snprintf(msg, sizeof msg, i == 0 ? "Replicate %d: probes in sample?"
                                     : "Replicate %d: withdraw, rinse, wipe dry, reinsert at the same depth.", i + 1);
    if (!waitEnter(msg)) { Serial.println("  Cancelled."); break; }
    delay(2000);   // let the probes settle after insertion

    float mv = readMoistureMv();
    float pct = moisturePctFromMv(mv);
    statAdd(rec.moistMv, mv); statAdd(rec.val[P_MOIST], pct);

    uint16_t raw[3];
    if (readNpkRaw(raw)) {
      statAdd(rec.nRaw, raw[0]); statAdd(rec.pRaw, raw[1]); statAdd(rec.kRaw, raw[2]);
      statAdd(rec.val[P_N], npkCal(raw[0], NPK_N_A, NPK_N_B));
      statAdd(rec.val[P_P], npkCal(raw[1], NPK_P_A, NPK_P_B));
      statAdd(rec.val[P_K], npkCal(raw[2], NPK_K_A, NPK_K_B));
      Serial.printf("  Replicate %d: moisture %.1f%% sat (%.0f mV) | raw N %u P %u K %u\n",
                    i + 1, pct, mv, raw[0], raw[1], raw[2]);
    } else {
      Serial.printf("  Replicate %d: moisture %.1f%% sat (%.0f mV) | NPK: NO REPLY (check wiring/power)\n",
                    i + 1, pct, mv);
    }
  }
  statFinish(rec.moistMv); statFinish(rec.nRaw); statFinish(rec.pRaw); statFinish(rec.kRaw);
  for (int i = 0; i < 4; i++) { statFinish(rec.val[ps[i]]); printValue(ps[i]); }
}

void runAssessment() {
  Assessment a = assess(toMeasurements(rec), MESTISO20_PROFILE);
  printReport(rec, a);
  Serial.println();
  printJson(rec, a);
  printCsv(rec, a);
}

// ---------------- calibration helpers ----------------
void liveCal(bool ph) {
  Serial.println(ph ? "\nLive pH probe: Po mV + temperature. Copy the steady Po mV into config.h."
                    : "\nLive moisture sensor mV. Dry = in air, Wet = in SATURATED soil. Copy into config.h.");
  Serial.println("Press Enter to stop.");
  while (!Serial.available()) {
    if (ph) {
      float t = readTempC(), po = readPhPoMv();
      Serial.printf("  Po %.0f mV | temp %.2f C | pH (current cal) %.2f\n", po, t, phFromMv(po, t));
    } else {
      float mv = readMoistureMv();
      Serial.printf("  moisture %.0f mV | %.1f %% sat (current cal)\n", mv, moisturePctFromMv(mv));
    }
    delay(1000);
  }
  readLine(line, sizeof line);
}

void rawOnce() {
  uint16_t raw[3];
  float t = readTempC();
  float po = readPhPoMv(), mv = readMoistureMv();
  bool ok = readNpkRaw(raw);
  Serial.printf("\nTemp %.2f C | pH Po %.0f mV (pH %.2f) | moisture %.0f mV (%.1f %% sat) | ",
                t, po, phFromMv(po, t), mv, moisturePctFromMv(mv));
  if (ok) Serial.printf("NPK raw N %u P %u K %u\n", raw[0], raw[1], raw[2]);
  else Serial.println("NPK no reply");
}

// ---------------- 'set' for testing logic with typed-in values ----------------
int paramIndex(const char *key) {
  for (int i = 0; i < P_COUNT; i++) if (strcmp(key, PARAM_KEYS[i]) == 0) return i;
  return -1;
}

void setManual(int p, float v) {
  statReset(rec.val[p]);
  statAdd(rec.val[p], v);
  statFinish(rec.val[p]);
  rec.manual[p] = true;
}

void demo() {
  recordReset(rec, "DEMO");
  setManual(P_SOILPH, 5.4f);   setManual(P_WATERPH, 7.1f); setManual(P_MOIST, 85.0f);
  setManual(P_N, 950.0f);      setManual(P_P, 7.0f);       setManual(P_K, 95.0f);
  Serial.println("\nDemo sample: soil pH 5.4, water pH 7.1, moisture 85%, N 950, P 7, K 95 (typed in)");
  runAssessment();
}

void showRecord() {
  Serial.printf("\nSample %s:\n", rec.code);
  for (int i = 0; i < P_COUNT; i++) printValue((Param)i);
}

void help() {
  Serial.println(F(
    "\nCOMMANDS\n"
    "  new <code>          start a new sample record (e.g. new S01)\n"
    "  water               measure water pH (3 replicates)\n"
    "  soil                measure soil pH, 1:1 slurry (3 replicates)\n"
    "  npk                 measure moisture + N, P, K (3 replicates)\n"
    "  assess              run the rule-based assessment on the current record\n"
    "  show                show current values\n"
    "  set <p> <value>     type in a value to test the logic (p = soilph waterph moist n p k)\n"
    "  clear <p> | all     remove one value or all\n"
    "  test                run decision-engine tests (Tables 3-7)\n"
    "  demo                assess a made-up sample\n"
    "  raw                 one raw reading from every sensor\n"
    "  cal ph | cal moist  live readings for calibration\n"
    "  csvhead             print the CSV header row\n"
    "  help                this list"));
}

static void serialLog(const char *s) { Serial.println(s); }

void handleCommand(char *cmd) {
  char *tok = strtok(cmd, " ");
  if (!tok) return;
  for (char *c = tok; *c; c++) *c = tolower(*c);
  char *a1 = strtok(NULL, " ");
  char *a2 = strtok(NULL, " ");

  if (!strcmp(tok, "help")) help();
  else if (!strcmp(tok, "new")) {
    recordReset(rec, a1 ? a1 : "S??");
    Serial.printf("New sample record: %s\n", rec.code);
  }
  else if (!strcmp(tok, "water")) measurePh(true);
  else if (!strcmp(tok, "soil")) measurePh(false);
  else if (!strcmp(tok, "npk")) measureNpkMoisture();
  else if (!strcmp(tok, "assess")) runAssessment();
  else if (!strcmp(tok, "show")) showRecord();
  else if (!strcmp(tok, "test")) { Serial.println("\nDecision engine tests:"); runEngineTests(serialLog); }
  else if (!strcmp(tok, "demo")) demo();
  else if (!strcmp(tok, "raw")) rawOnce();
  else if (!strcmp(tok, "csvhead")) printCsvHeader();
  else if (!strcmp(tok, "cal") && a1 && !strcmp(a1, "ph")) liveCal(true);
  else if (!strcmp(tok, "cal") && a1 && !strcmp(a1, "moist")) liveCal(false);
  else if (!strcmp(tok, "set") && a1 && a2) {
    int p = paramIndex(a1);
    if (p < 0) Serial.println("Unknown parameter. Use: soilph waterph moist n p k");
    else { setManual(p, atof(a2)); printValue((Param)p); }
  }
  else if (!strcmp(tok, "clear") && a1) {
    if (!strcmp(a1, "all")) { recordReset(rec, rec.code); Serial.println("Cleared."); }
    else {
      int p = paramIndex(a1);
      if (p < 0) Serial.println("Unknown parameter.");
      else { statReset(rec.val[p]); rec.manual[p] = false; Serial.printf("Cleared %s\n", a1); }
    }
  }
  else Serial.println("Unknown command - type help");
}

// ---------------- setup / loop ----------------
void setup() {
  Serial.begin(115200);
  delay(1500);
  sensorsBegin();
  recordReset(rec, "S??");
  Serial.println("\n=== AgroMind logic test v0.1 - Mestiso 20 profile ===");
  Serial.printf("Calibration: pH %s | moisture %s | NPK %s\n",
                PH_CALIBRATED ? "done" : "PLACEHOLDER", MOIST_CALIBRATED ? "done" : "PLACEHOLDER",
                NPK_CALIBRATED ? "done" : "raw (a=0, b=1)");
  help();
  Serial.print("\n> ");
}

void loop() {
  if (pollLine(line, sizeof line)) {
    Serial.println(line);
    handleCommand(line);
    Serial.print("\n> ");
  }
}
