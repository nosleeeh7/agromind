# AgroMind sensor testing - handoff (updated Dec 5, 2026, 3:30 am)

Status: running on Gleza's HP laptop (desktop-85nr46r), NOT khalilsdevice.
Currently on the board: live dashboard sketch (claude/agromind_live_dashboard.ino, saved on the laptop as agromind_sensor_test). Phone: Wi-Fi AgroMind-Tester / agromind123, http://192.168.4.1. agromind_logic is saved on the laptop in Documents\Arduino\agromind_logic but NOT uploaded yet.

## Overall (end of Dec 4-5 session): all 4 sensors working
- DS18B20 temperature: PASSED (no offset needed)
  - Room air: 28.81 C mean, SD 0.15 C. Ice water (packed crushed ice): 0.35 +/- 0.03 C (within +/-0.5 C). Warm water: 48.29 +/- 0.03 C (no reference thermometer). Settles within ~60 s.
- pH (PH-4502C): CALIBRATED + VERIFIED (saved in ESP32 flash)
  - Offset (BNC shorted) ~2.50 V. Buffers: 6.86 -> 2540 mV, 4.01 -> 2985 mV, 9.18 -> 2193 mV.
  - pH = 23.4625 - 0.0065221 x Po_mV ; slope -153.4 mV/pH (dashboard) ; R^2 = 0.9998 ; max error 0.04 pH.
  - Verification re-dip 6.86: first 2.588 V (not settled), after 3-5 min 2.550 V = pH 6.83 (error -0.03). Wait 3-5 min after changing buffers/samples.
  - For agromind_logic config.h: PH_V401_MV 2985, PH_V686_MV 2540, PH_V918_MV 2193, PH_CALIBRATED true.
- NPK (RS485, 4800 baud, addr 1): WORKING, sensor stable; sampling method needs fixing
  - Air baseline 0/0/0 before and after.
  - Trial 1 (same cup): N 6/7/6, P 10/11/11, K 25/27/25 -> CV 9.1 / 5.4 / 4.5 %.
  - Trial 2: N 7/5(or 6)/6, P 12/9(10)/9, K 28/22(24)/22 -> CV ~9-17 %.
  - Trial 3 (logged 30-45 s each): rep1 8/12.4/29.8, rep2 6/10/23.8, rep3 5/8/20 -> CV 20-24 %. Within one insertion readings stable (+/-1). Between insertions values DROP each rep (first highest) -> sample disturbance/drying in a small cup, not sensor instability. Readings also rise for ~1-2 min after insertion.
  - Fix: one homogenized, moistened soil split into 3 covered cups (1 insertion per cup) or a large pot with insertions 5-10 cm apart; 2-min settling before logging; 30-s log. Replicates = same soil, never different soils.
- Soil moisture: WORKING AGAIN (wiring fixed). Air 1872 mV (earlier 1868), water 421 mV (below the line). Span ~1450 mV.
  - Still to do: confirm 421 mV is stable on re-dip, then dashboard Clear -> Record DRY (air) -> Record WET (water); check ~0 % air / ~100 % water. For agromind_logic, WET should ideally be SATURATED site soil.

## Arduino IDE settings (HP)
- ESP32 core 3.3.12. Board: ESP32S3 Dev Module; Port: COM10 (CH343, VID 1A86 PID 55D3)
- Flash Size 16MB; PSRAM: OPI PSRAM; USB CDC On Boot: Disabled
- Libraries: OneWire, DallasTemperature
- Serial Monitor: 115200 baud, New Line. If blank after upload, close and reopen the Serial Monitor tab.
- A new sketch name forces a full rebuild (~10 min on this laptop).

## Wiring
- DS18B20: 3V3, GND, DATA->GPIO 5, 4.7k DATA-3V3
- Moisture v2.0: 3V3, GND, AOUT->GPIO 1
- PH-4502C: V+->5V, G->GND, Po->10k->GPIO 2->20k->GND
- MAX3485: 3V3, GND, RO->GPIO 18, DI->GPIO 17, DE+RE->GPIO 4, A->NPK yellow, B->NPK blue
- NPK: brown->5V, black->GND. All grounds common. Avoid GPIO 35/36/37.

## Logic test sketch v0.1 (claude/agromind_logic/)
- Files: agromind_logic.ino, config.h, reference_profile.h, sensors.h, decision_engine.h, engine_tests.h, output.h.
- Commands: test, demo, new S01, water, soil, npk, assess, show, set <p> <value>, clear, raw, cal ph, cal moist, csvhead, help.

## Next session plan
1. Moisture: confirm wet stability, then Clear -> Record DRY -> Record WET; check 0 % / 100 %; repeatability (3 dips).
2. Moisture in soil: dry soil, moist soil, saturated soil (% should increase).
3. NPK repeatability redo with the 3-cup method (target CV < 10 %); optional fertilizer test (values should rise).
4. Interference check: pH probe + NPK probe in the same sample, compare to each alone.
5. Copy calibration values into agromind_logic config.h, upload, run 'test' (27 passed) and 'demo', then one full sample run (new S01 -> water -> soil -> npk -> assess).
6. Compile Chapter 4 testing tables from the CSV logs.
