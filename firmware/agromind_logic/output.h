// =====================================================================
//  AgroMind - output.h
//  Layer 5: output. Readable report + one-line JSON + CSV line.
//  The JSON line is the same payload that will later go to the
//  CrowPanel (UART) and to the web app (Wi-Fi).
// =====================================================================
#pragma once
#include <Arduino.h>
#include "sensors.h"
#include "decision_engine.h"
#include "reference_profile.h"

enum Param { P_SOILPH = 0, P_WATERPH, P_MOIST, P_N, P_P, P_K, P_COUNT };
static const char *PARAM_KEYS[P_COUNT] = { "soilph", "waterph", "moist", "n", "p", "k" };

// Everything recorded for one sample (e.g. S01 / W01)
struct SampleRecord {
  char code[16];
  Stat val[P_COUNT];          // calibrated values per replicate
  bool manual[P_COUNT];       // true = typed in with 'set' (logic testing), not measured
  Stat waterPoMv, soilPoMv, moistMv, nRaw, pRaw, kRaw;   // raw values, kept for calibration
  float tempWaterC, tempSoilC;
};

inline void recordReset(SampleRecord &r, const char *code) {
  char keep[sizeof(r.code)];
  strncpy(keep, code, sizeof(keep) - 1); keep[sizeof(keep) - 1] = 0;   // code may point into r
  memset(&r, 0, sizeof(r));
  strncpy(r.code, keep, sizeof(r.code) - 1);
  for (int i = 0; i < P_COUNT; i++) { statReset(r.val[i]); r.manual[i] = false; }
  statReset(r.waterPoMv); statReset(r.soilPoMv); statReset(r.moistMv);
  statReset(r.nRaw); statReset(r.pRaw); statReset(r.kRaw);
  r.tempWaterC = r.tempSoilC = NAN;
}

inline Measurements toMeasurements(const SampleRecord &r) {
  Measurements m;
  m.soilPh      = r.val[P_SOILPH].mean;
  m.waterPh     = r.val[P_WATERPH].mean;
  m.moisturePct = r.val[P_MOIST].mean;
  m.n = r.val[P_N].mean;
  m.p = r.val[P_P].mean;
  m.k = r.val[P_K].mean;
  return m;
}

// ---------- helpers ----------
inline void fmtNum(char *buf, size_t len, double v, int dec) {
  if (isnan(v)) snprintf(buf, len, "-");
  else snprintf(buf, len, "%.*f", dec, v);
}
inline void jsonNum(char *buf, size_t len, double v, int dec) {
  if (isnan(v)) snprintf(buf, len, "null");
  else snprintf(buf, len, "%.*f", dec, v);
}
inline const char *srcTag(const SampleRecord &r, Param p) {
  if (r.val[p].n == 0) return "";
  if (r.manual[p]) return " [typed in]";
  bool cal = (p == P_SOILPH || p == P_WATERPH) ? PH_CALIBRATED
           : (p == P_MOIST) ? MOIST_CALIBRATED : NPK_CALIBRATED;
  return cal ? "" : " [UNCALIBRATED]";
}

// ---------- readable report ----------
inline void printParamRow(const char *name, const SampleRecord &r, Param p, const char *unit,
                          int dec, Rating rating) {
  char m[16], sd[16], cv[16];
  fmtNum(m, sizeof m, r.val[p].mean, dec);
  fmtNum(sd, sizeof sd, r.val[p].sd, dec);
  fmtNum(cv, sizeof cv, r.val[p].cv, 1);
  Serial.printf("  %-16s %9s %-8s SD %-7s CV %-5s%%  -> %s%s%s\n", name, m, unit, sd, cv,
                ratingLabel(rating), srcTag(r, p), r.val[p].unstable ? " [pH not stable]" : "");
}

inline void printNutrientRow(const NutrientResult &nr) {
  if (nr.rating == R_NOT_MEASURED) { Serial.printf("  %-16s not measured\n", nr.name); return; }
  Serial.printf("  %-16s measured %8.1f | ref %6.0f | gap %7.1f | index %.2f | %s%s\n",
                nr.name, nr.measured, nr.ref, nr.gap, nr.index, ratingLabel(nr.rating),
                nr.meetsRef ? " (meets/exceeds reference)" : "");
}

inline void printReport(const SampleRecord &r, const Assessment &a) {
  Serial.printf("\n================ AgroMind assessment: %s ================\n", r.code);
  Serial.println("Reference profile: adopted lowland-rice criteria applied to Mestiso 20 (NSIC Rc 204H)");
  Serial.println("\nMeasured parameters (mean of replicates):");
  printParamRow("Soil pH (1:1)",  r, P_SOILPH,  "",      2, a.soilPh);
  printParamRow("Water pH",       r, P_WATERPH, "",      2, a.waterPh);
  printParamRow("Soil moisture",  r, P_MOIST,   "% sat", 1, a.moisture);
  printParamRow("Nitrogen",       r, P_N,       "mg/kg", 1, a.n.rating);
  printParamRow("Phosphorus",     r, P_P,       "mg/kg", 1, a.p.rating);
  printParamRow("Potassium",      r, P_K,       "mg/kg", 1, a.k.rating);

  Serial.println("\nNutrient gap analysis:");
  printNutrientRow(a.n); printNutrientRow(a.p); printNutrientRow(a.k);

  Serial.printf("\nOVERALL SOIL AND WATER CONDITION: %s\n", overallLabel(a.overall));
  if (a.nbyiValid) {
    Serial.printf("NBYI: %.1f %%   (NBYI-scaled reference yield: %.2f t/ha)\n", a.nbyiPct, a.nbyiScaledTha);
    Serial.println("  Study-defined index - not a yield prediction.");
    if (a.nonNutrientWarning) Serial.println("  WARNING: a non-nutrient factor (pH or moisture) may be limiting.");
  } else {
    Serial.println("NBYI: needs N, P and K");
  }
  Serial.println("\nRecommendations:");
  for (int i = 0; i < a.recCount; i++) Serial.printf("  %d. %s\n", i + 1, a.recs[i]);
  if (a.recCount == 0) Serial.println("  (none - measure more parameters)");
  Serial.println("Supplementary information only; does not replace laboratory analysis or expert advice.");
}

// ---------- JSON (one line, starts with JSON:) ----------
inline void printJson(const SampleRecord &r, const Assessment &a) {
  char b[12][16];
  jsonNum(b[0], 16, r.val[P_SOILPH].mean, 2);
  jsonNum(b[1], 16, r.val[P_WATERPH].mean, 2);
  jsonNum(b[2], 16, r.val[P_MOIST].mean, 1);
  jsonNum(b[3], 16, a.n.measured, 1); jsonNum(b[4], 16, a.n.gap, 1); jsonNum(b[5], 16, a.n.index, 3);
  jsonNum(b[6], 16, a.p.measured, 1); jsonNum(b[7], 16, a.p.gap, 1); jsonNum(b[8], 16, a.p.index, 3);
  jsonNum(b[9], 16, a.k.measured, 1); jsonNum(b[10], 16, a.k.gap, 1); jsonNum(b[11], 16, a.k.index, 3);
  char nbyi[16], nbyiT[16];
  jsonNum(nbyi, 16, a.nbyiPct, 1); jsonNum(nbyiT, 16, a.nbyiScaledTha, 2);

  Serial.printf("JSON:{\"sample\":\"%s\",\"profile\":\"Mestiso20\","
                "\"soilPh\":{\"value\":%s,\"rating\":\"%s\"},"
                "\"waterPh\":{\"value\":%s,\"rating\":\"%s\"},"
                "\"moisture\":{\"value\":%s,\"rating\":\"%s\"},",
                r.code, b[0], ratingLabel(a.soilPh), b[1], ratingLabel(a.waterPh),
                b[2], ratingLabel(a.moisture));
  Serial.printf("\"n\":{\"value\":%s,\"ref\":%.0f,\"gap\":%s,\"index\":%s,\"rating\":\"%s\"},"
                "\"p\":{\"value\":%s,\"ref\":%.0f,\"gap\":%s,\"index\":%s,\"rating\":\"%s\"},"
                "\"k\":{\"value\":%s,\"ref\":%.0f,\"gap\":%s,\"index\":%s,\"rating\":\"%s\"},",
                b[3], a.n.ref, b[4], b[5], ratingLabel(a.n.rating),
                b[6], a.p.ref, b[7], b[8], ratingLabel(a.p.rating),
                b[9], a.k.ref, b[10], b[11], ratingLabel(a.k.rating));
  Serial.printf("\"overall\":\"%s\",\"nbyiPct\":%s,\"nbyiScaledTha\":%s,\"nonNutrientWarning\":%s,\"recCount\":%d}\n",
                overallLabel(a.overall), nbyi, nbyiT, a.nonNutrientWarning ? "true" : "false", a.recCount);
}

// ---------- CSV (one line, starts with CSV:) - paste into a spreadsheet ----------
inline void printCsvHeader() {
  Serial.println("CSV:sample,temp_water_C,water_pH,water_Po_mV,temp_soil_C,soil_pH,soil_Po_mV,"
                 "moist_pct_sat,moist_mV,N_raw,N_cal,N_cv,P_raw,P_cal,P_cv,K_raw,K_cal,K_cv,overall,nbyi_pct");
}
inline void printCsv(const SampleRecord &r, const Assessment &a) {
  char v[20][16];
  fmtNum(v[0], 16, r.tempWaterC, 2);   fmtNum(v[1], 16, r.val[P_WATERPH].mean, 2); fmtNum(v[2], 16, r.waterPoMv.mean, 0);
  fmtNum(v[3], 16, r.tempSoilC, 2);    fmtNum(v[4], 16, r.val[P_SOILPH].mean, 2);  fmtNum(v[5], 16, r.soilPoMv.mean, 0);
  fmtNum(v[6], 16, r.val[P_MOIST].mean, 1); fmtNum(v[7], 16, r.moistMv.mean, 0);
  fmtNum(v[8], 16, r.nRaw.mean, 1); fmtNum(v[9], 16, r.val[P_N].mean, 1); fmtNum(v[10], 16, r.val[P_N].cv, 1);
  fmtNum(v[11], 16, r.pRaw.mean, 1); fmtNum(v[12], 16, r.val[P_P].mean, 1); fmtNum(v[13], 16, r.val[P_P].cv, 1);
  fmtNum(v[14], 16, r.kRaw.mean, 1); fmtNum(v[15], 16, r.val[P_K].mean, 1); fmtNum(v[16], 16, r.val[P_K].cv, 1);
  fmtNum(v[17], 16, a.nbyiPct, 1);
  Serial.printf("CSV:%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s\n", r.code,
                v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10],
                v[11], v[12], v[13], v[14], v[15], v[16], overallLabel(a.overall), v[17]);
}
