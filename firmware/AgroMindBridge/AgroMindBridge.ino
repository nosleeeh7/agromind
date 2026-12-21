// ESP32 Arduino core 3.x, ArduinoJson 7. Sampling only. No actuator GPIO.
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <NetworkClientSecure.h>
#include <time.h>
#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif

const String endpoint = AGROMIND_ENDPOINT;
String testId;
String pending;
unsigned long sequenceNumber = 0;
unsigned long lastPoll = 0;
unsigned long lastContact = 0;
const unsigned long intervalMs = 1000;
const unsigned long abandonAfterMs = 15000;

void setSampling(const String &id) {
  if (id == testId) return;
  testId = id;
  sequenceNumber = 0;
  pending = "";
  // Put any probe start/stop calls here. Clear queued pre-test serial data.
  while (Serial.available()) Serial.read();
  Serial.println(testId.isEmpty() ? "Sampling stopped" : "Sampling started");
}

// Replace the body with existing probe reads, or provide one complete line of
// JSON via Serial at 115200 baud per sample. Only called during a test.
// Example input format in README.md. Missing channels stay null.
bool readSensors(JsonObject out) {
  if (!Serial.available()) return false;
  String line = Serial.readStringUntil('\n');
  JsonDocument input;
  if (deserializeJson(input, line)) {
    Serial.println("Invalid sensor JSON");
    return false;
  }
  bool received = false;
  for (const char *key : {"n", "p", "k", "ph", "moisture", "temp"}) {
    if (input[key].is<double>() && isfinite(input[key].as<double>())) {
      out[key] = input[key].as<double>();
      received = true;
    } else {
      out[key] = nullptr;
    }
  }
  return received;
}

void makePacket() {
  JsonDocument packet;
  packet["hardware"]["rssi"] = WiFi.RSSI();
  // Optionally provide batteryV, batteryPct and sdMounted in hardware.
  packet["state"] = testId.isEmpty() ? "idle" : "running";
  if (!testId.isEmpty()) {
    packet["runId"] = testId;
    JsonObject readings = packet["readings"].to<JsonObject>();
    if (readSensors(readings) && !readings.isNull() && readings.size()) {
      packet["seq"] = sequenceNumber++;
    } else {
      packet.remove("readings"); // Still acknowledge Start even without a sample.
    }
  }
  serializeJson(packet, pending);
}

void exchangeWithDashboard(NetworkClient &client) {
  HTTPClient http;
  http.setConnectTimeout(2500);
  http.setTimeout(3000);
  if (!http.begin(client, endpoint)) return;
  http.addHeader("Content-Type", "application/json");
  http.addHeader("Authorization", String("Bearer ") + DEVICE_TOKEN);
  if (pending.isEmpty()) makePacket();
  int status = http.POST(pending);
  if (status == 200) {
    JsonDocument reply;
    if (!deserializeJson(reply, http.getString())) {
      String command = reply["command"] | "";
      String id = reply["runId"] | "";
      if (command == "start" && testId.isEmpty() && id.length() == 36) {
        setSampling(id);
      } else if (command == "stop" && id == testId) {
        setSampling("");
      } else if (command != "none") {
        http.end();
        return;
      }
      lastContact = millis();
      pending = "";
    }
  } else {
    Serial.printf("Dashboard HTTP status %d\n", status);
    // Retry a lost response with the same sequence number. A rejected
    // malformed sample should not block future device commands.
    if (status == 400 || status == 413) pending = "";
  }
  http.end();
}

void setup() {
  Serial.begin(115200);
  Serial.setTimeout(100);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_NAME, WIFI_PASS);
  if (endpoint.startsWith("https://")) configTime(0, 0, "pool.ntp.org", "time.google.com");
}

void loop() {
  unsigned long now = millis();
  if (!testId.isEmpty() && now - lastContact >= abandonAfterMs) {
    Serial.println("Server contact lost");
    setSampling("");
  }
  if (WiFi.status() != WL_CONNECTED || now - lastPoll < intervalMs) {
    delay(10);
    return;
  }
  lastPoll = now;
  if (endpoint.startsWith("https://")) {
    if (!strlen(ROOT_CA_PEM) || time(nullptr) < 1700000000) {
      Serial.println("HTTPS needs a root CA certificate and a synced clock");
      return;
    }
    NetworkClientSecure client;
    client.setCACert(ROOT_CA_PEM);
    exchangeWithDashboard(client);
  } else if (endpoint.startsWith("http://")) {
    // Plain HTTP is for an isolated, trusted test network only.
    NetworkClient client;
    exchangeWithDashboard(client);
  }
}
