// =====================================================================
//  AgroMind - decision_engine.h
//  Rule-based decision support (Chapter 3: nutrient gap, nutrient index,
//  condition rating, overall classification, NBYI, recommendations).
//
//  PURE LOGIC: no Arduino code, no sensors. It takes numbers in and gives
//  an Assessment out, so it can be tested with typed-in values ('set'
//  command) or on a PC (test_pc/), before the sensors are calibrated.
// =====================================================================
#pragma once
#include <math.h>
#include <stdio.h>
#include <string.h>

// ---------------- Types ----------------
struct ReferenceProfile {
  double refN, refP, refK;               // Table 3 (mg/kg)
  double idxSuitable, idxMarginal;       // Table 5 cut-offs
  double soilPhSuitLo, soilPhSuitHi, soilPhMargLo;
  double waterPhSuitLo, waterPhSuitHi, waterPhMargLo, waterPhMargHi;
  double moistSuit, moistMarg;           // % of saturation
  double refYieldTha;                    // Mestiso 20 average yield
};

// NAN = parameter not measured yet
struct Measurements {
  double soilPh, waterPh, moisturePct, n, p, k;
};

enum Rating { R_NOT_MEASURED = 0, R_SUITABLE, R_MARGINAL, R_NOT_SUITABLE };
enum Overall { O_INCOMPLETE = 0, O_SUITABLE, O_MODERATELY_SUITABLE, O_NOT_SUITABLE };

struct NutrientResult {
  const char *name;
  double measured, ref;
  double gap;        // ref - measured, 0 if measured >= ref (mg/kg)
  double index;      // measured / ref
  bool meetsRef;     // measured >= ref (flag only; excess is not a gap)
  Rating rating;
};

#define MAX_RECS 10
#define REC_LEN  260

struct Assessment {
  NutrientResult n, p, k;
  Rating soilPh, waterPh, moisture;
  Overall overall;
  bool nbyiValid;            // needs N, P and K
  double S;                  // min(1, In, Ip, Ik)
  double nbyiPct;            // S x 100
  double nbyiScaledTha;      // S x reference yield (NOT a yield prediction)
  bool nonNutrientWarning;   // soil pH, water pH or moisture Not suitable
  int recCount;
  char recs[MAX_RECS][REC_LEN];
};

// ---------------- Labels ----------------
inline const char *ratingLabel(Rating r) {
  switch (r) {
    case R_SUITABLE: return "Suitable";
    case R_MARGINAL: return "Marginal";
    case R_NOT_SUITABLE: return "Not suitable";
    default: return "Not measured";
  }
}
inline const char *overallLabel(Overall o) {
  switch (o) {
    case O_SUITABLE: return "Suitable";
    case O_MODERATELY_SUITABLE: return "Moderately suitable";
    case O_NOT_SUITABLE: return "Not suitable";
    default: return "Incomplete (not all 6 parameters measured)";
  }
}
inline const char *indexBandLabel(Rating r) {
  switch (r) {
    case R_SUITABLE: return "at least 90% of adopted reference";
    case R_MARGINAL: return "60% to below 90% of adopted reference";
    case R_NOT_SUITABLE: return "below 60% of adopted reference";
    default: return "not measured";
  }
}

// ---------------- Rules ----------------
static const double AGROMIND_EPS = 1e-9;   // avoids 0.8999999 vs 0.90 rounding at the cut-offs

inline bool isMeasured(double v) { return !isnan(v); }

// Nutrient gap + index + class (Equations / Table 5)
inline NutrientResult rateNutrient(const char *name, double measured, double ref,
                                   const ReferenceProfile &rp) {
  NutrientResult r;
  r.name = name; r.measured = measured; r.ref = ref;
  r.gap = NAN; r.index = NAN; r.meetsRef = false; r.rating = R_NOT_MEASURED;
  if (!isMeasured(measured) || ref <= 0) return r;
  if (measured < 0) measured = 0;               // sensor can't be negative
  r.measured = measured;
  r.gap = (measured >= ref) ? 0.0 : ref - measured;
  r.index = measured / ref;
  r.meetsRef = measured >= ref;
  if (r.index >= rp.idxSuitable - AGROMIND_EPS)      r.rating = R_SUITABLE;
  else if (r.index >= rp.idxMarginal - AGROMIND_EPS) r.rating = R_MARGINAL;
  else                                      r.rating = R_NOT_SUITABLE;
  return r;
}

// Table 4: soil pH (1:1)
inline Rating rateSoilPh(double v, const ReferenceProfile &rp) {
  if (!isMeasured(v)) return R_NOT_MEASURED;
  if (v >= rp.soilPhSuitLo - AGROMIND_EPS && v <= rp.soilPhSuitHi + AGROMIND_EPS) return R_SUITABLE;
  if (v >= rp.soilPhMargLo - AGROMIND_EPS && v < rp.soilPhSuitLo) return R_MARGINAL;
  return R_NOT_SUITABLE;   // below 5.1 or above 6.8
}

// Table 4: water pH
inline Rating rateWaterPh(double v, const ReferenceProfile &rp) {
  if (!isMeasured(v)) return R_NOT_MEASURED;
  if (v >= rp.waterPhSuitLo - AGROMIND_EPS && v <= rp.waterPhSuitHi + AGROMIND_EPS) return R_SUITABLE;
  if (v >= rp.waterPhMargLo - AGROMIND_EPS && v <= rp.waterPhMargHi + AGROMIND_EPS) return R_MARGINAL;
  return R_NOT_SUITABLE;
}

// Table 4: soil moisture (% of saturation)
inline Rating rateMoisture(double v, const ReferenceProfile &rp) {
  if (!isMeasured(v)) return R_NOT_MEASURED;
  if (v >= rp.moistSuit - AGROMIND_EPS) return R_SUITABLE;
  if (v >= rp.moistMarg - AGROMIND_EPS) return R_MARGINAL;
  return R_NOT_SUITABLE;
}

inline void addRec(Assessment &a, const char *fmt, const char *arg = "") {
  if (a.recCount >= MAX_RECS) return;
  snprintf(a.recs[a.recCount], REC_LEN, fmt, arg);
  a.recCount++;
}

// Table 7: recommendation rules
inline void buildRecommendations(Assessment &a, const Measurements &m, const ReferenceProfile &rp) {
  const NutrientResult *nut[3] = { &a.n, &a.p, &a.k };
  for (int i = 0; i < 3; i++) {
    const NutrientResult &r = *nut[i];
    if (r.rating == R_NOT_SUITABLE)
      addRec(a, "%s is below 60%% of adopted reference: consult an agricultural technician for a "
                "site-specific fertilizer plan, then retest. (General BSWM range for hybrid rice: "
                "N 60-120, P2O5 20-60, K2O 30-60 kg/ha - information only, not a computed rate.)", r.name);
    else if (r.rating == R_MARGINAL)
      addRec(a, "%s is 60%% to below 90%% of adopted reference: consult an agricultural technician "
                "about supplemental fertilization, then retest. (General BSWM range - information only.)", r.name);
    else if (r.rating == R_SUITABLE)
      addRec(a, "%s is at least 90%% of adopted reference: plan any maintenance fertilization with an "
                "agricultural technician. (Crop removal ~17 kg N, 3 kg P, 17 kg K per ton of palay - "
                "information only.)", r.name);
  }
  if (isMeasured(m.soilPh) && m.soilPh < rp.soilPhSuitLo)
    addRec(a, "Soil pH is below the suitable range: consult an agricultural technician about liming "
              "and water management (lime requirement is not computed by AgroMind).");
  bool soilHigh = isMeasured(m.soilPh) && m.soilPh > rp.soilPhSuitHi + AGROMIND_EPS;
  bool waterOut = isMeasured(m.waterPh) && a.waterPh != R_SUITABLE;
  if (soilHigh || waterOut)
    addRec(a, "%s: consult an agricultural technician and retest.",
           soilHigh && waterOut ? "Soil pH is above the suitable range and water pH is outside its range"
           : soilHigh ? "Soil pH is above the suitable range" : "Water pH is outside its range");
  if (isMeasured(m.moisturePct) && m.moisturePct < rp.moistSuit - AGROMIND_EPS)
    addRec(a, "Soil moisture is below the suitable range: apply irrigation or water management to bring "
              "the soil toward near-saturated conditions (amount decided by the farmer or technician).");
}

// ---------------- Main entry ----------------
inline Assessment assess(const Measurements &m, const ReferenceProfile &rp) {
  Assessment a;
  memset(&a, 0, sizeof(a));

  a.n = rateNutrient("Nitrogen (N)",   m.n, rp.refN, rp);
  a.p = rateNutrient("Phosphorus (P)", m.p, rp.refP, rp);
  a.k = rateNutrient("Potassium (K)",  m.k, rp.refK, rp);
  a.soilPh   = rateSoilPh(m.soilPh, rp);
  a.waterPh  = rateWaterPh(m.waterPh, rp);
  a.moisture = rateMoisture(m.moisturePct, rp);

  // Table 6: overall = most limiting parameter (Law of the Minimum)
  Rating all[6] = { a.soilPh, a.waterPh, a.moisture, a.n.rating, a.p.rating, a.k.rating };
  bool anyMissing = false, anyNot = false, anyMarg = false;
  for (int i = 0; i < 6; i++) {
    if (all[i] == R_NOT_MEASURED) anyMissing = true;
    if (all[i] == R_NOT_SUITABLE) anyNot = true;
    if (all[i] == R_MARGINAL) anyMarg = true;
  }
  if (anyNot)          a.overall = O_NOT_SUITABLE;        // already decided even if incomplete
  else if (anyMissing) a.overall = O_INCOMPLETE;
  else if (anyMarg)    a.overall = O_MODERATELY_SUITABLE;
  else                 a.overall = O_SUITABLE;

  // NBYI: S = min(1, In, Ip, Ik)
  a.nbyiValid = a.n.rating != R_NOT_MEASURED && a.p.rating != R_NOT_MEASURED &&
                a.k.rating != R_NOT_MEASURED;
  if (a.nbyiValid) {
    double s = 1.0;
    if (a.n.index < s) s = a.n.index;
    if (a.p.index < s) s = a.p.index;
    if (a.k.index < s) s = a.k.index;
    a.S = s;
    a.nbyiPct = s * 100.0;
    a.nbyiScaledTha = s * rp.refYieldTha;
  } else {
    a.S = a.nbyiPct = a.nbyiScaledTha = NAN;
  }
  a.nonNutrientWarning = a.soilPh == R_NOT_SUITABLE || a.waterPh == R_NOT_SUITABLE ||
                         a.moisture == R_NOT_SUITABLE;

  buildRecommendations(a, m, rp);
  return a;
}
