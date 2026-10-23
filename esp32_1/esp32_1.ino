#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <esp_system.h>
#include "config.h"

constexpr uint32_t UPDATE_MS = 100;
constexpr uint32_t MAX_LEASE_MS = 300;
constexpr uint32_t MAX_ROUND_TRIP_MS = 250;
constexpr uint32_t WIFI_ATTEMPT_MS = 30000;
char bootId[17];
int userInput = 0;
int previousPinValue = -1;
uint32_t commandDeadline = 0;
uint32_t lastPost = 0;
uint32_t lastWifiAttempt = 0;

void scanWiFi() {
  Serial.printf("Scanning for Wi-Fi; configured SSID=[%s]\n", WIFI_SSID);
  const int count = WiFi.scanNetworks(false, true);
  if (count < 0) {
    Serial.printf("Wi-Fi scan failed (%d).\n", count);
  } else {
    bool found = false;
    Serial.printf("Wi-Fi scan: %d networks found\n", count);
    for (int i = 0; i < count; ++i) {
      const String ssid = WiFi.SSID(i);
      const bool matches = ssid == WIFI_SSID;
      found = found || matches;
      Serial.printf("  SSID=[%s] channel=%ld RSSI=%ld security=%d%s\n",
                    ssid.c_str(), static_cast<long>(WiFi.channel(i)),
                    static_cast<long>(WiFi.RSSI(i)),
                    static_cast<int>(WiFi.encryptionType(i)),
                    matches ? " <-- CONFIGURED HOTSPOT" : "");
    }
    Serial.println(found ? "Configured hotspot is visible. Attempting connection."
                         : "Configured hotspot is NOT visible in this scan.");
  }
  WiFi.scanDelete();
}

void onWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
  if (event == ARDUINO_EVENT_WIFI_STA_CONNECTED) {
    Serial.println("Wi-Fi associated; waiting for an IP address...");
  } else if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
    Serial.printf("Wi-Fi connected. ESP32 IP: %s; server: %s\n",
                  WiFi.localIP().toString().c_str(), SERVER_URL);
  } else if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
    const unsigned reason = info.wifi_sta_disconnected.reason;
    Serial.printf("Wi-Fi disconnected; reason=%u\n", reason);
    if (reason == 201) {
      Serial.println("Hotspot not found. Check exact iPhone name, Allow Others to Join, and Maximize Compatibility.");
    } else if (reason == 202 || reason == 15 || reason == 204) {
      Serial.println("Authentication/handshake failed. Check hotspot password and Maximize Compatibility.");
    }
  }
}

// Preliminary test: show received input on USB Serial, without motor outputs.
void setUserInput(int input) {
  if (input == userInput) return;
  userInput = input;
  if (input == 1) Serial.println("User input: W (forward)");
  else if (input == -1) Serial.println("User input: S (reverse)");
  else Serial.println("User input: STOP");
}

void clearUserInput() {
  commandDeadline = 0;
  setUserInput(0);
}

void exchange() {
  const int pinValue = digitalRead(TEST_INPUT_PIN);
  if (pinValue != previousPinValue) {
    Serial.printf("GPIO %d: %d\n", TEST_INPUT_PIN, pinValue);
    previousPinValue = pinValue;
  }
  JsonDocument sample;
  sample["name"] = CAR_NAME;
  sample["boot_id"] = bootId;
  sample["digital_pin"] = TEST_INPUT_PIN;
  sample["digital_value"] = pinValue;
  String body;
  serializeJson(sample, body);

  WiFiClient client;
  HTTPClient http;
  http.setConnectTimeout(120);
  http.setTimeout(120);
  http.setReuse(false);
  const String url = String(SERVER_URL) + "/api/robots/" + CAR_ID + "/telemetry";
  if (!http.begin(client, url)) { clearUserInput(); return; }
  http.addHeader("Content-Type", "application/json");
  http.addHeader("Authorization", String("Bearer ") + ROBOT_TOKEN);
  const uint32_t requestAt = millis();
  const int status = http.POST(body);
  String response;
  if (status == HTTP_CODE_OK) response = http.getString();
  http.end();
  if (status != HTTP_CODE_OK || millis() - requestAt > MAX_ROUND_TRIP_MS) {
    clearUserInput();
    Serial.printf("Telemetry request failed or timed out (HTTP %d)\n", status);
    return;
  }

  JsonDocument command;
  if (deserializeJson(command, response) || !command["left"].is<int>() ||
      !command["ttl_ms"].is<int>() || !command["game_active"].is<bool>()) {
    clearUserInput(); return;
  }
  const int input = command["left"].as<int>();
  const int ttl = command["ttl_ms"].as<int>();
  if (input < -1 || input > 1 || ttl <= 0 || ttl > static_cast<int>(MAX_LEASE_MS) ||
      !command["game_active"].as<bool>() || millis() - requestAt >= static_cast<uint32_t>(ttl)) {
    clearUserInput(); return;
  }
  commandDeadline = requestAt + static_cast<uint32_t>(ttl);
  setUserInput(input);
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  pinMode(TEST_INPUT_PIN, INPUT_PULLUP);
  snprintf(bootId, sizeof(bootId), "%08lx%08lx",
           static_cast<unsigned long>(esp_random()), static_cast<unsigned long>(esp_random()));
  WiFi.mode(WIFI_STA);
  WiFi.onEvent(onWiFiEvent);
  // Use one retry mechanism. Let each attempt finish before starting another.
  WiFi.setAutoReconnect(false);
  Serial.println("Wi-Fi diagnostics v3: startup network scan; 30-second connection timeout.");
  scanWiFi();
  Serial.printf("Connecting to Wi-Fi SSID: [%s]\n", WIFI_SSID);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  lastWifiAttempt = millis();
  Serial.printf("Preliminary test: reading GPIO %d; user input starts at STOP.\n", TEST_INPUT_PIN);
}

void loop() {
  const uint32_t now = millis();
  if (commandDeadline != 0 && static_cast<int32_t>(now - commandDeadline) >= 0) clearUserInput();
  if (WiFi.status() != WL_CONNECTED) {
    clearUserInput();
    if (now - lastWifiAttempt >= WIFI_ATTEMPT_MS) {
      lastWifiAttempt = now;
      Serial.printf("Still waiting for Wi-Fi (status=%d); retrying [%s]\n",
                    static_cast<int>(WiFi.status()), WIFI_SSID);
      // Cancel a pending connection before beginning the next attempt.
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    }
  } else if (now - lastPost >= UPDATE_MS) {
    lastWifiAttempt = now;
    lastPost = now;
    exchange();
  }
  delay(1);
}
