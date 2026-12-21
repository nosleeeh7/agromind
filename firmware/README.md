# AgroMind · integrated ESP32-S3 field assessment

## Upload once

Open [agromind_assessment.ino](agromind_assessment/agromind_assessment.ino) in Arduino IDE. Keep the entire sketch folder together. The earlier agromind_live_dashboard sketch remains the diagnostics-only fallback.

1. In this workspace the local, ignored `secrets.h` uses the original access point name and password. In a fresh copy of the kit, copy `secrets.example.h` to `secrets.h` in the sketch folder and replace the password with a private value of 8–63 characters. Keep credentials out of source control.
2. Use ESP32S3 Dev Module with 16 MB flash, OPI PSRAM, USB CDC On Boot disabled, default partition scheme, and Erase All Flash Before Sketch Upload disabled. This preserves the existing `agromind` calibration namespace. Use the connected board's actual USB port. Tested build uses ESP32 core 3.2.0, OneWire 2.3.8 and DallasTemperature 4.0.6.
3. End any active recording before Verify and Upload. Join AgroMind-Tester after the board reboots. Keep this access point private. The board accepts local Wi-Fi commands from connected clients.
4. Start the dashboard using Node.js 24 and open http://127.0.0.1:3030/ on that PC. If the dashboard is already running, refresh it. **Sensor Diagnostics** retains Start, Stop, calibration, history and exports. **Field Assessment** needs this integrated firmware. The old sketch and alternate push bridge support diagnostics only.
5. In Sensor Diagnostics, check each probe, then open the ESP32 calibration page while idle. Review the stored values before changing any of them. Field assessments require valid descending pH buffer voltages for 4.01, 6.86 and 9.18, plus either dry/wet moisture points or the fitted site model. The reference temperature is saved when recording the 6.86 point with a healthy DS18B20 and sampling enabled. Existing points without this temperature produce an uncompensated warning. Calibrate at a consistent temperature.

## One assessment per paired location

- Choose **Field Assessment → Live**. Enter the paired water and soil IDs, sample date and location. The only enabled research profile is Mestiso 20. For practice, **Demo** replays simulated C++ results and shortens each timer to three seconds. Demo results stay separate from live results.
- With water loaded, place the pH and temperature probes and confirm. Keep the probes still until the board acknowledges the reading. Each confirmation starts one 30-second board timer. Rinse, reposition and confirm separately for each of three water replicates. Aim for about a minute between readings.
- Empty, clean and dry the same capsule. Load the field-moist paddy mud without dilution. Use the assigned positions for pH, temperature, moisture and NPK. Avoid forcing a glass bulb into compact material. Confirm each of three insertions separately. Record direct mud pH as a field measurement and evaluate its bias versus laboratory 1:1 pH.
- A failed or suspect required probe leaves the same step open for retry. Temperature is optional for provisional use. A missing temperature never becomes zero. Stop and investigate drift or interference before using the procedure in a study. The 30 seconds is a fixed wait, not proof of stability.
- Review the result, then download the two-page PDF or CSV. Choose **New Sample** to close this record. **Assessment history** retains completed and partial records locally. Partial records with readings export to CSV. You can cancel between readings or during the wait. Never treat the raw diagnostic preview as a replicate.
- Keep the board powered. After a browser refresh or a dropped Wi-Fi response, reconnect using the original dashboard. The ESP32 holds the current session in RAM. A board restart interrupts it and preserves the last synchronized rows in SQLite. Confirmations are checked against the assessment ID and current step. The board returns to its prior sampling state after completion or cancellation.

## Calibration and limitations

Only the main ESP32 evaluates live data. The firmware adapts the [AgroMind C++ engine](https://github.com/nosleeeh7/agromind/tree/main/firmware/agromind_logic) and its original profile and 27 tests. The EPS constant was renamed to avoid an ESP32 header collision. The live testing drivers, Wi-Fi access point, /data, /pause and /setcal are retained. The new /assessment route returns state via GET and accepts revision-checked commands via POST. The web dashboard is the operator interface. CrowPanel UART support is pending hardware.

The diagnostic pH preview uses the original linear fit. Assessment uses the two slopes around 6.86 and applies temperature correction when both temperatures are known. The three calibrated readings are averaged. Sample SD uses n−1. CV is omitted for pH and zero means. The scaled reference yield is an expression of the study index, not a harvest prediction. Recommendations do not calculate application rates.

Use [site_calibration.h](agromind_assessment/site_calibration.h) for measured lab coefficients and update the version before uploading. Use the 20 designated calibration samples for the NPK fits and reserve the 10 evaluation samples. Each NPK correction uses max(0, a + b × raw). Mark an unreliable fit accordingly. The site model uses GMC = c + d × mV and relative moisture = 100 × GMC / saturation GMC. Leave unset coefficients alone until measured. Raw NPK, endpoint moisture and missing temperature compensation mark the assessment preliminary. CSV includes the raw measurements and coefficient snapshot. No fitted coefficients or verified field accuracy are assumed.

## Development checks

Run `node --test` from the project folder. With a C++17 compiler, compile `test/field_run.cpp` and run it. It checks the engine, 729 complete rating combinations, countdown rollover, duplicate confirmation, failed-sensor retry, cancellation and statistics. Its standard output is the JSON fixture for `lib/assessment-demo.json`. Regenerate the fixture whenever the profile or decision logic changes. Field assessments and diagnostic runs are stored separately in `data/agromind.db`. Optional Supabase backup covers named diagnostics only.
