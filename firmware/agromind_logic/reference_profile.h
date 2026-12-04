// =====================================================================
//  AgroMind - reference_profile.h
//  Adopted lowland-rice reference criteria applied to Mestiso 20
//  (Chapter 3, Tables 3, 4 and 5). If the paper changes, change it here.
// =====================================================================
#pragma once
#include "decision_engine.h"

static const ReferenceProfile MESTISO20_PROFILE = {
  // ---- Table 3: nutrient reference values (mg/kg) ----
  1200.0,   // N  - total N critical limit (0.12%)
  10.0,     // P  - Olsen P
  80.0,     // K  - exchangeable K (~0.20 meq/100 g)

  // ---- Table 5: nutrient index cut-offs (study-defined) ----
  0.90,     // index >= this  -> Suitable ("at least 90% of reference")
  0.60,     // index >= this  -> Marginal ("60% to below 90%"); below -> Not suitable

  // ---- Table 4: soil pH (1:1) ----
  5.6, 6.8, // suitable 5.6 - 6.8
  5.1,      // marginal 5.1 to below 5.6; below 5.1 or above 6.8 = Not suitable

  // ---- Table 4: water pH ----
  6.5, 8.4, // suitable 6.5 - 8.4
  6.0, 9.0, // marginal 6.0 to <6.5 and >8.4 to 9.0; outside = Not suitable

  // ---- Table 4: soil moisture (% of saturation moisture) ----
  80.0,     // >= 80 suitable
  70.0,     // 70 to <80 marginal; <70 Not suitable

  // ---- NBYI reference yield (PhilRice average for Mestiso 20) ----
  6.4       // t/ha
};
