// =====================================================================
//  AgroMind - engine_tests.h
//  Test cases for the decision engine, taken from Chapter 3 Tables 3-7.
//  Run on the ESP32 with the 'test' command, or on a PC (test_pc/).
// =====================================================================
#pragma once
#include "decision_engine.h"
#include "reference_profile.h"

typedef void (*TestLog)(const char *line);

struct TestCtx { int pass, fail; TestLog log; };

inline void check(TestCtx &t, bool ok, const char *what) {
  char buf[200];
  snprintf(buf, sizeof(buf), "  [%s] %s", ok ? "PASS" : "FAIL", what);
  t.log(buf);
  if (ok) t.pass++; else t.fail++;
}
inline bool approxEq(double a, double b) { return fabs(a - b) < 1e-6; }

inline Measurements allGood() {
  // Every parameter comfortably Suitable
  Measurements m = { 6.2, 7.2, 90.0, 1300.0, 12.0, 100.0 };
  return m;
}

// Returns number of failures
inline int runEngineTests(TestLog log) {
  TestCtx t = { 0, 0, log };
  const ReferenceProfile &rp = MESTISO20_PROFILE;
  Assessment a; Measurements m;

  log("-- Nutrient gap and index (Table 3, Table 5) --");
  a = assess(allGood(), rp);
  check(t, a.n.gap == 0 && a.n.meetsRef, "N above reference -> gap 0, flagged as meeting reference");
  m = allGood(); m.p = 7;  a = assess(m, rp);
  check(t, approxEq(a.p.gap, 3) && approxEq(a.p.index, 0.70) && a.p.rating == R_MARGINAL,
        "P = 7 mg/kg -> gap 3, index 0.70, Marginal (paper's worked example)");
  m = allGood(); m.n = 1080; a = assess(m, rp);
  check(t, a.n.rating == R_SUITABLE && approxEq(a.n.gap, 120),
        "N = 1080 (index exactly 0.90) -> Suitable, but gap 120 still reported");
  m = allGood(); m.n = 1079; a = assess(m, rp);
  check(t, a.n.rating == R_MARGINAL, "N = 1079 (index 0.899) -> Marginal");
  m = allGood(); m.k = 48; a = assess(m, rp);
  check(t, a.k.rating == R_MARGINAL, "K = 48 (index exactly 0.60) -> Marginal");
  m = allGood(); m.k = 47; a = assess(m, rp);
  check(t, a.k.rating == R_NOT_SUITABLE, "K = 47 (index 0.5875) -> Not suitable");
  m = allGood(); m.p = 0; a = assess(m, rp);
  check(t, approxEq(a.p.gap, 10) && approxEq(a.p.index, 0) && a.p.rating == R_NOT_SUITABLE,
        "P = 0 -> gap 10, index 0, Not suitable");

  log("-- Soil pH, water pH, moisture (Table 4) --");
  check(t, rateSoilPh(5.6, rp) == R_SUITABLE && rateSoilPh(6.8, rp) == R_SUITABLE,
        "Soil pH 5.6 and 6.8 -> Suitable (range edges)");
  check(t, rateSoilPh(5.1, rp) == R_MARGINAL && rateSoilPh(5.59, rp) == R_MARGINAL,
        "Soil pH 5.1 and 5.59 -> Marginal");
  check(t, rateSoilPh(5.0, rp) == R_NOT_SUITABLE && rateSoilPh(6.9, rp) == R_NOT_SUITABLE,
        "Soil pH 5.0 and 6.9 -> Not suitable");
  check(t, rateWaterPh(6.5, rp) == R_SUITABLE && rateWaterPh(8.4, rp) == R_SUITABLE,
        "Water pH 6.5 and 8.4 -> Suitable");
  check(t, rateWaterPh(6.0, rp) == R_MARGINAL && rateWaterPh(9.0, rp) == R_MARGINAL,
        "Water pH 6.0 and 9.0 -> Marginal");
  check(t, rateWaterPh(5.9, rp) == R_NOT_SUITABLE && rateWaterPh(9.1, rp) == R_NOT_SUITABLE,
        "Water pH 5.9 and 9.1 -> Not suitable");
  check(t, rateMoisture(80, rp) == R_SUITABLE && rateMoisture(70, rp) == R_MARGINAL &&
           rateMoisture(69.9, rp) == R_NOT_SUITABLE,
        "Moisture 80 / 70 / 69.9 % of saturation -> Suitable / Marginal / Not suitable");

  log("-- Overall classification (Table 6) --");
  a = assess(allGood(), rp);
  check(t, a.overall == O_SUITABLE, "All six Suitable -> Suitable");
  m = allGood(); m.waterPh = 6.2; a = assess(m, rp);
  check(t, a.overall == O_MODERATELY_SUITABLE, "Five Suitable + one Marginal -> Moderately suitable");
  m = allGood(); m.waterPh = 6.2; m.k = 30; a = assess(m, rp);
  check(t, a.overall == O_NOT_SUITABLE, "One Marginal + one Not suitable -> Not suitable");
  m = allGood(); m.waterPh = NAN; a = assess(m, rp);
  check(t, a.overall == O_INCOMPLETE, "Water pH not measured -> Incomplete");

  log("-- NBYI (Equations 7 and 8) --");
  a = assess(allGood(), rp);
  check(t, approxEq(a.S, 1.0) && approxEq(a.nbyiPct, 100) && approxEq(a.nbyiScaledTha, 6.4),
        "All nutrients above reference -> S capped at 1, NBYI 100%, 6.4 t/ha");
  m = allGood(); m.n = 900; m.p = 7; m.k = 60; a = assess(m, rp);
  check(t, approxEq(a.S, 0.70) && approxEq(a.nbyiPct, 70) && approxEq(a.nbyiScaledTha, 4.48),
        "N 0.75, P 0.70, K 0.75 -> lowest index 0.70, NBYI 70%, 4.48 t/ha");
  m = allGood(); m.soilPh = 5.0; a = assess(m, rp);
  check(t, a.nonNutrientWarning && approxEq(a.nbyiPct, 100),
        "Soil pH Not suitable -> NBYI still shown, with non-nutrient warning");
  m = allGood(); m.moisturePct = 75; a = assess(m, rp);
  check(t, !a.nonNutrientWarning, "Moisture only Marginal -> no warning");

  log("-- Recommendations (Table 7) --");
  a = assess(allGood(), rp);
  check(t, a.recCount == 3, "All Suitable -> 3 maintenance recommendations (N, P, K) only");
  m = allGood(); m.soilPh = 5.3; a = assess(m, rp);
  check(t, a.recCount == 4 && strstr(a.recs[3], "liming") != NULL,
        "Soil pH 5.3 -> liming consultation added");
  m = allGood(); m.soilPh = 7.2; m.waterPh = 9.5; a = assess(m, rp);
  check(t, a.recCount == 4 && strstr(a.recs[3], "retest") != NULL,
        "Soil pH high + water pH out of range -> ONE combined retest recommendation");
  m = allGood(); m.moisturePct = 60; a = assess(m, rp);
  check(t, a.recCount == 4 && strstr(a.recs[3], "irrigation") != NULL,
        "Moisture 60% -> irrigation recommendation");
  m = allGood(); m.n = 500; a = assess(m, rp);
  check(t, strstr(a.recs[0], "below 60%") != NULL, "N 500 -> 'below 60%' fertilizer-plan recommendation");

  char buf[80];
  snprintf(buf, sizeof(buf), "RESULT: %d passed, %d failed", t.pass, t.fail);
  log(buf);
  return t.fail;
}
