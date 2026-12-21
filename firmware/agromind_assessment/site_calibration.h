#pragma once
#include "field_run.h"
// Change the version whenever coefficients change. Values are frozen at Start.
inline void applySiteCalibration(field::Calibration &cal) {
  cal.version="bench-1";
  // Set only after fitting to the site's lab data. R is moisture signal in mV.
  // cal.c = ...; cal.d = ...; cal.sat = ...; // GMC = c + d*R, sat = GMC at saturation
  // cal.nutrients[0] = {intercept, slope, true, reliable}; // N
  // cal.nutrients[1] = {intercept, slope, true, reliable}; // P
  // cal.nutrients[2] = {intercept, slope, true, reliable}; // K
}
