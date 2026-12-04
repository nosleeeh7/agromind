// =====================================================================
//  AgroMind - config.h
//  Pins, measurement protocol and CALIBRATION values.
//  Edit this file after each calibration session - no other file needs
//  to change.
// =====================================================================
#pragma once

// ---------- Pins (same wiring as agromind_sensor_status_web.ino) ----------
#define PIN_DS18B20    5     // DATA, 4.7k pull-up to 3V3
#define PIN_MOISTURE   1     // AOUT (ADC1)
#define PIN_PH         2     // Po -> 10k -> GPIO2 -> 20k -> GND (ADC1)
#define PIN_RS485_RX   18    // MAX3485 RO
#define PIN_RS485_TX   17    // MAX3485 DI
#define PIN_RS485_DE   4     // MAX3485 DE+RE

#define PH_DIVIDER     1.5f  // Po = GPIO voltage x 1.5 (10k + 20k divider)

// ---------- RS485 NPK sensor (confirmed working) ----------
#define NPK_ADDR       1
#define NPK_BAUD       4800
#define NPK_REG        0x001E   // N, P, K registers (3 x 16-bit, mg/kg)

// ---------- Measurement protocol (Chapter 3 sampling protocol) ----------
#define N_REPLICATES      3      // replicate readings per parameter per sample
#define ADC_SAMPLES       40     // ADC samples averaged per reading
#define PH_STABLE_WINDOW  5      // pH must stay steady over this many 1-s readings
#define PH_STABLE_SPAN    0.03f  // ... within this many pH units
#define PH_TIMEOUT_S      60     // give up waiting for a stable pH after this

// =====================================================================
//  CALIBRATION  (placeholders marked PLACEHOLDER - replace with your own)
// =====================================================================

// ---- pH (PH-4502C): Po voltage in mV at each buffer, at PH_CAL_TEMP_C ----
// Use the 'cal ph' command with the probe in each buffer and copy the
// stable Po mV here. Placeholders assume Po = 2.50 V near pH 7 and
// ~180 mV per pH unit.
#define PH_V401_MV     3030.0f   // PLACEHOLDER  buffer pH 4.01
#define PH_V686_MV     2525.0f   // PLACEHOLDER  buffer pH 6.86
#define PH_V918_MV     2105.0f   // PLACEHOLDER  buffer pH 9.18
#define PH_CAL_TEMP_C  25.0f     // buffer temperature during calibration
#define PH_CALIBRATED  false     // set to true once the 3 values above are real

// ---- Capacitive moisture: mV at the dry and saturated points ----
// Output = % of saturation moisture (Table 4 uses this unit).
// Dry point measured Dec 4 (in air). Wet point should be the sensor in
// SATURATED site soil (use 'cal moist').
#define MOIST_DRY_MV   2192.0f   // measured Dec 4, 2026 (in air)
#define MOIST_WET_MV   1000.0f   // PLACEHOLDER - saturated soil
#define MOIST_CALIBRATED false

// ---- NPK linear correction: lab = a + b x sensor (fit on 20 calibration samples) ----
// Until lab results arrive, a = 0 and b = 1 (raw sensor values pass through).
#define NPK_N_A  0.0f
#define NPK_N_B  1.0f
#define NPK_P_A  0.0f
#define NPK_P_B  1.0f
#define NPK_K_A  0.0f
#define NPK_K_B  1.0f
#define NPK_CALIBRATED false
