# AgroMind field dashboard

Open [Field Assessment and firmware setup](firmware/README.md) for the six manual confirmations, calibration, hardware upload, and reports. This dashboard runs offline on Node.js 24. Choose **Field Assessment → Demo** to rehearse without hardware. The older live dashboard sketch still works in **Sensor Diagnostics**.

## Sensor Diagnostics with the ESP32-S3

1. Power the ESP32-S3 and connect **this PC** to **AgroMind-Tester** Wi-Fi. Stay connected even if Windows reports no internet. The board creates the network. Leave `DEVICE_MODE=esp32-ap` selected. Select **Sensor Diagnostics**. The original live sketch and integrated assessment sketch both support this mode.
2. Open [AgroMind on this PC](http://127.0.0.1:3030/). If the server has stopped, double-click **Start AgroMind.cmd** or run `npm start` here. No package installation is required. Use one server process per database. **Live** should show ESP32 online and the four probe statuses. If it stays offline, check [the board's own page](http://192.168.4.1/) and [its JSON readings](http://192.168.4.1/data) from the same PC. A different sketch such as `agromind_logic` does not expose this web interface.
3. Verify the probe signals against the board before recording. The pH and moisture cards show raw mV even when a calibrated pH or percentage is unavailable. The board handles calibration. If needed, use **Open ESP32 calibration** while idle, then close that tab. The dashboard never writes calibration settings. Avoid controlling sampling from two pages at once.
4. Select **Mestiso 20 (NSIC Rc 204H)**, set the area and enter a field ID that identifies the material and replicate, such as `S01-SOIL-R1`. Use a separate run for a water pH measurement. There is one physical pH channel. Verify the sample, then press **Start Diagnostic Test**. A board already sampling enters recording on the next fresh reading. A paused board resumes first.
5. Check the sample count and probe statuses. Press **Stop Test** and wait for **Paused**. Choose **Save Results** to name the run, or leave it as a draft. **Download PDF** saves a report directly to the browser's downloads. **Export CSV** includes all recorded rows. Both exports are also available in **Test History** for completed tests with readings. Closing your browser does not stop an active test.
6. Choose **New Sample** to close the run and clear its readings, counter, timer, field ID and capsule verification. The cultivar and area stay selected. Enter the next ID, verify the capsule and start again. The previous result stays in **Test History**, even if unnamed. Each new run starts with its own first reading. The ESP32 hardware counter continues independently and is preserved in the CSV under `board_reading`.

### What gets recorded

- The PC checks `http://192.168.4.1/data` on a local 192.168.4.x network. Board counter `n` identifies a reading. Nitrogen comes from `npk.n`. Only new counters enter the archive. Temperature, moisture and pH update roughly every second. NPK refreshes roughly every three seconds, so multiple rows can contain the same NPK measurement. The firmware has no separate NPK timestamp.
- The CSV includes board counter, uptime, OK/CHECK/FAIL for each probe, raw measurements, pH and moisture calibration points, pH slope and RS485 speed. A suspect or failed channel stays blank in the normalized display and measurement columns. Raw values remain available for troubleshooting. Zero is recorded as zero. A probe can be electrically OK while its calibration is missing.
- The dashboard reads the pause flag before using the firmware's `/pause` toggle, sends it at most once per requested transition, then checks the next data packet. A Start expires after 10 seconds. Stop ends local recording right away. If a pause cannot be confirmed within 15 seconds, the test is marked interrupted and can still be saved. Check the actual sampling state on the board before proceeding. A board restart or external pause during a run also marks it interrupted.
- This view provides continuous diagnostics. For six guided, operator-confirmed readings and the C++ decision engine, choose **Field Assessment** with the integrated firmware.

The [desktop](docs/esp32-desktop-simulation.png) and [mobile](docs/esp32-mobile-simulation.png) screenshots use a simulated ESP32 response, with the moisture wet point intentionally missing.

## Rehearse Sensor Diagnostics

1. Open [the dashboard](http://127.0.0.1:3030/) on the server PC. If it is stopped, double-click **Start AgroMind.cmd** in this folder or run `npm start` with Node.js 24. No dependency installation is required. Keep one server process running per database.
2. Choose **Sensor Diagnostics → Demo**, enter the area in hectares and a field ID, then turn on **Soil Capsule Verification**.
3. Click **Start Diagnostic Test**. Wait for recording to begin and the sample count to rise. Check N, P, K, sample pH, moisture, and temperature. The six trends show recent samples.
4. Click **Stop Test**. Once the device confirms it is idle, select **Save Results**, give the run a name, and open **Test History** to check it. Use **Export CSV** for all samples or **Download PDF** for a one-page report with final readings, minimums, means, maximums and valid counts. Missing measurements are excluded from the statistics. Select **New Sample** to set up another test.
5. Switch to **Live** before the hardware test. Demo has its own simulated board and cannot command the ESP32. Demo records are labeled and stay local.

## Optional alternate firmware for a networked server

Skip this section for the current AgroMind-Tester sketch. The separate bridge sends data to a server on a shared network. It cannot read your existing probes until you integrate their drivers or supply sensor JSON. Uploading the bridge would replace the current testing sketch.

The operator and the board have different access. The PC opens the dashboard through loopback. The board sends outbound HTTP requests to the PC's Wi-Fi address. Use the included plain HTTP setup only on an isolated, trusted bench network. Use HTTPS with a trusted certificate for other networks.

1. For this alternate mode only, set `DEVICE_MODE=push` and `HOST=0.0.0.0` in `.env` with the matching token in `firmware/AgroMindBridge/secrets.h`. These local files were generated as a pair on the original PC. For a fresh checkout with neither file, run `npm run pair` or `npm run pair -- 192.168.1.10` with the PC's Wi-Fi IPv4 address. The command will not overwrite existing files. Restart the server if its settings changed.
2. Enter the Wi-Fi name and password in `firmware/AgroMindBridge/secrets.h` locally. Confirm the IP in `AGROMIND_ENDPOINT` matches the test PC's Wi-Fi IPv4 address from `ipconfig`. The board cannot use 127.0.0.1. If the IP changes, edit that endpoint and rebuild the sketch. Keep the matching device token private. Both files are excluded from Git. This workspace is in OneDrive, so consider its sync settings before storing credentials.
3. **If you already have firmware on the board**, keep its source and integrate the exchange logic from [AgroMindBridge.ino](firmware/AgroMindBridge/AgroMindBridge.ino) or implement the protocol below. Uploading a different sketch replaces the running program. The included sketch uses Arduino ESP32 core 3.x and ArduinoJson 7. It was compiled for ESP32 Dev Module using core 3.2.0 and ArduinoJson 7.4.3.
4. For an end-to-end bench check with a spare board, open the sketch in Arduino IDE, select the actual board and port, and upload. Connect the board and PC to the same Wi-Fi. If needed, allow Node.js inbound TCP port 3030 on the private test network. Check that Wi-Fi client isolation is off. No internet port forwarding is needed.
5. Wait for **ESP32 online** in Live. Verify the capsule, then start a run. The bridge reports its running state even while it has no sensor input. To check the connection, use Serial Monitor at 115200 baud, line ending Newline. Send one JSON object per line, waiting at least one second between lines. Label any run made with hand-entered values as a bench check, since it uses the Live endpoint.

```json
{"n":45,"p":12.5,"k":110,"ph":6.25,"moisture":82.4,"temp":28.1}
```

6. For actual soil measurements, feed the probe controller's JSON to Serial or replace the body of `readSensors(JsonObject out)` with your calibrated sensor reads. Set the six keys above, use null for unavailable channels, and return true when a fresh sample is ready. Return false to send just a heartbeat. Add any probe initialization in `setup()` and sampling on/off calls in `setSampling()`. The sample sketch has no board-specific pin assignments, calibration, RS485 register map, SD driver, battery conversion or trapdoor control.
7. Confirm readings on the dashboard match the source, including a zero and a missing channel. Stop and wait for idle confirmation. Save, then open the CSV and verify the field ID, units, timestamp and sample count before collecting field data.

### Alternate bridge protocol

Send `POST /api/device` about once a second, including when idle. Use `Content-Type: application/json` and `Authorization: Bearer <DEVICE_TOKEN>`. One physical device should own the token. The dashboard polls the server once per second.

| Board sends | Server response | Board action |
| --- | --- | --- |
| `{"state":"idle"}` | `{"command":"none"}` | Remain idle and keep checking |
| Same packet after the operator starts | `{"command":"start","runId":"<uuid>"}` | Start sampling and remember this ID |
| `{"state":"running","runId":"<uuid>"}` | `{"command":"none"}` | Confirm running even before data arrives |
| Running packet with a sample | `{"command":"none"}` | Increment sequence for the next new sample |
| Running packet after Stop | `{"command":"stop","runId":"<uuid>"}` | Stop sampling, then report idle to confirm |

Example running packet, with optional hardware information included.

```json
{
  "state": "running",
  "runId": "<uuid returned by start>",
  "seq": 0,
  "readings": {"n": 45, "p": 12.5, "k": 110, "ph": 6.25, "moisture": 82.4, "temp": 28.1},
  "hardware": {"rssi": -57, "batteryV": 13.2, "batteryPct": 88, "sdMounted": true}
}
```

N, P and K use mg/kg, pH is dimensionless, moisture uses percent, and temp uses °C. Use numbers or null. A heartbeat may omit readings and seq. Sample seq starts at zero and increases for the current run. Retry the same number if a response is lost. Duplicate and older numbers do not enter the log. The server timestamps receipt in UTC. Hardware status is optional on every exchange.

After 10 seconds without a valid message the connection is marked offline. A start request expires after 10 seconds. A stop request stays queued during a disconnect. The supplied sketch stops its sampling loop after about 15 seconds without a valid reply and reports idle when back online. Avoid relying on a network command as an emergency stop. A mismatched or orphaned run receives a stop command. Closing the browser does not stop a test.

## Results and reports

- Each accepted sample is recorded to `data/agromind.db` in SQLite. Unnamed tests remain as drafts. Server restarts retain earlier measurements and mark open runs as interrupted. Save adds a name to a completed run with measurements. A draft can also be saved from history.
- The in-memory dashboard window holds 120 samples. CSV export uses the complete database record. Readings are timestamped at the server. Numeric zero and missing readings are distinct.
- Diagnostic reports summarize the final reading and the full run. Assessment records and reports use their own local history. Optional Supabase backup applies only to named diagnostic runs.

## Optional Supabase and web hosting

The running installation uses local storage. To add Supabase backup, apply [supabase/schema.sql](supabase/schema.sql) in a Supabase project's SQL editor, then set `SUPABASE_URL` and `SUPABASE_SECRET_KEY` in the server environment and restart. Use a server secret from the [Supabase API keys guide](https://supabase.com/docs/guides/getting-started/api-keys). Never put it in the browser or ESP32. On Save the server upserts the named Live result, including samples, via the [Supabase Data API](https://supabase.com/docs/guides/api). A failed backup shows a warning and can be retried with **Save again** in Test History. The history view reads local SQLite, so keep that database backed up.

The built-in ESP32 access point requires a local PC on the board's Wi-Fi. If that network lacks internet during Save, reconnect to an internet network after stopping and select **Save again** to retry a configured backup.

For a hosted version using the alternate bridge, run a single Node 24 process with a persistent writable `DATA_DIR`, `DEVICE_MODE=push`, `HOST=0.0.0.0`, a random `DEVICE_TOKEN`, and a separate random `OPERATOR_PASSWORD` of at least 20 characters. The HTTP Basic username is `agromind`. Require HTTPS at the reverse proxy, preserve the original Host header, and restrict direct access to the backend port. Point the ESP32 to the HTTPS /api/device URL and supply its root CA PEM in secrets.h. Blank operator password is for the PC-only setup. No public site or cloud database is provisioned automatically.

## Development

Run `node --test` for command-state, HTTP, storage, authentication, backup retry and restart checks. The test server uses an isolated database. Stop a foreground server with Ctrl+C after ending active tests. A background server can be identified using `Get-NetTCPConnection -LocalPort 3030 -State Listen` in PowerShell and closed by its owning PID in Task Manager after verifying the process.


