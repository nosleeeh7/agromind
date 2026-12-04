# AgroMind

Portable soil and water assessment system for **Mestiso 20 (NSIC Rc 204H)** hybrid rice.
ESP32-S3 firmware that reads soil pH, water pH, soil moisture, N-P-K and temperature, then runs a
rule-based assessment (nutrient gap, nutrient index, overall suitability, NBYI, recommendations)
based on Chapter 3 of the thesis.

BS Computer Engineering thesis – Holy Cross of Davao College. Adviser: Engr. Rex Amido.

## Repository layout

| Path | What it is |
|---|---|
| `firmware/agromind_logic/` | Main logic sketch (v0.1): sensors → calibration → 3 replicates → rule-based assessment. `config.h` holds pins and calibration values. |
| `firmware/agromind_live_dashboard/` | Live testing dashboard hosted by the ESP32 (charts, pH/moisture calibration, CSV log). |
| `firmware/agromind_sensor_status_web/` | Sensor connection checker + simple web status page. |
| `firmware/agromind_sensor_status/` | Sensor connection checker (Serial Monitor only). |
| `firmware/agromind_sensor_test/` | First sensor integration test (read, stream CSV, repeatability, calibration commands). |
| `docs/testing-handoff.md` | Sensor testing log, calibration results, wiring and next steps. |

Each sketch is in a folder with the same name, so it opens directly in the Arduino IDE.

## Hardware

- ESP32-S3-DevKitC-1-N16R8
- DS18B20 temperature probe – GPIO 5 (4.7k pull-up to 3V3)
- Capacitive soil moisture v2.0 – GPIO 1
- PH-4502C glass pH kit – Po → 10k → GPIO 2 → 20k → GND (5V supply)
- RS485 NPK sensor via MAX3485 – RO GPIO 18, DI GPIO 17, DE+RE GPIO 4 (4800 baud, address 1)

All grounds common. Avoid GPIO 35/36/37 (PSRAM).

## Arduino IDE settings

- ESP32 core 3.3.x, board **ESP32S3 Dev Module**
- Flash Size 16MB, PSRAM **OPI PSRAM**, USB CDC On Boot **Disabled**
- Libraries: OneWire, DallasTemperature
- Serial Monitor: 115200 baud, New Line

## Calibration status (Dec 5, 2026)

- pH: calibrated (4.01 → 2985 mV, 6.86 → 2540 mV, 9.18 → 2193 mV). Not yet copied into `agromind_logic/config.h`.
- Moisture: air ≈ 1872 mV, water ≈ 421 mV; saturated-soil wet point still to do.
- NPK: working; lab correction (a, b) pending laboratory results.

See `docs/testing-handoff.md` for details.
