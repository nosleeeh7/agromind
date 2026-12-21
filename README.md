# AgroMind

Portable soil and water assessment system for **Mestiso 20 (NSIC Rc 204H)** hybrid rice.
ESP32-S3 firmware that reads soil pH, water pH, soil moisture, N-P-K and temperature, then runs a
rule-based assessment (nutrient gap, nutrient index, overall suitability, NBYI, recommendations)
based on Chapter 3 of the thesis.

BS Computer Engineering thesis – Holy Cross of Davao College. Adviser: Engr. Rex Amido.

## Run the live web dashboard

1. Install Node.js 24 and open a terminal in the repository root.
2. Run `npm start` or double-click **Start AgroMind.cmd** on Windows. The dashboard includes its fonts and PDF library for offline use.
3. Open [AgroMind on this computer](http://127.0.0.1:3030/) and choose **Field Assessment → Demo** to try all six confirmations without hardware.
4. For live use, follow the [ESP32-S3 setup guide](firmware/README.md). Copy `secrets.example.h` to `secrets.h` in the integrated sketch folder and set your own private Wi-Fi password. Connect the laptop to the board's access point and select **Live**.

| Task | What to use |
|---|---|
| Run the guided assessment and diagnostics | [Integrated ESP32 sketch](firmware/agromind_assessment/agromind_assessment.ino) plus [web dashboard](public/index.html) served by [Node.js](server.mjs) |
| Run the original ESP32-hosted diagnostic page | [Original live dashboard sketch](firmware/agromind_live_dashboard/agromind_live_dashboard.ino) |
| Review setup, recording, reports and optional backup | [Dashboard guide](DASHBOARD.md) |

Each field assessment pairs three water readings with three direct paddy mud readings. Confirm each insertion manually. The ESP32 waits 30 seconds per live replicate and computes the Mestiso 20 assessment. Review calibration warnings before interpreting the results. The NBYI-scaled reference yield is a study index, not a harvest prediction.

The web dashboard keeps field assessments and diagnostic sessions in separate local histories. Both support direct PDF and CSV downloads. Run `node --test` for the automated server checks.

[Desktop demo preview](docs/assessment-desktop.png) · [Mobile demo preview](docs/assessment-mobile.png)

## Repository layout

| Path | What it is |
|---|---|
| `firmware/agromind_logic/` | Standalone logic test sketch (v0.1) with sensors → calibration → 3 replicates → rule-based assessment. `config.h` holds pins and calibration values. |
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

- Board **ESP32S3 Dev Module**. The integrated sketch was built with core 3.2.0. The original testing setup used 3.3.x.
- Flash Size 16MB, PSRAM **OPI PSRAM**, USB CDC On Boot **Disabled**
- Libraries: OneWire, DallasTemperature
- Serial Monitor: 115200 baud, New Line

## Calibration status (Dec 5, 2026)

- pH: calibrated (4.01 → 2985 mV, 6.86 → 2540 mV, 9.18 → 2193 mV). Not yet copied into `agromind_logic/config.h`.
- Moisture: air ≈ 1872 mV, water ≈ 421 mV; saturated-soil wet point still to do.
- NPK: working; lab correction (a, b) pending laboratory results.

See `docs/testing-handoff.md` for details.
