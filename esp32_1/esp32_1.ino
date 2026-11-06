#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <cstring>
#include "config.h"
#include "sensor_telemetry.h"

constexpr uint32_t UPDATE_MS = 100;
constexpr uint32_t MAX_LEASE_MS = 300;
constexpr uint32_t MAX_ROUND_TRIP_MS = 250;
constexpr uint32_t WIFI_ATTEMPT_MS = 30000;
constexpr uint32_t UART_COMMAND_MS = 50;
constexpr uint32_t JOYSTICK_STALE_MS = 300;
constexpr uint32_t ESPNOW_RETRY_MS = 5000;
constexpr uint8_t MOTOR_COMMAND_FLAG = 0x80;
portMUX_TYPE commandMux = portMUX_INITIALIZER_UNLOCKED;
portMUX_TYPE joystickPacketMux = portMUX_INITIALIZER_UNLOCKED;
char joystickPacket[48];
uint32_t joystickPacketAt = 0;
bool joystickPacketPending = false;
bool espNowReady = false;
uint32_t lastEspNowAttempt = 0;
uint32_t lastJoystickSequence = 0;
uint32_t lastJoystickAcceptedAt = 0;
bool haveJoystickSequence = false;
char bootId[17];
int userInput = 0;
int joystickPercent = 0;
uint32_t joystickAt = 0;
int previousPinValue = -1;
uint32_t commandDeadline = 0;
uint32_t lastPost = 0;
uint32_t lastWifiAttempt = 0;
bool syncTimerRunning = false;
uint32_t syncTimerDeadline = 0;
int previousTimerSecond = -1;

void printSyncTimer() {
  if (!syncTimerRunning) return;
  const int32_t left = static_cast<int32_t>(syncTimerDeadline - millis());
  const int seconds = left > 0 ? (left + 999) / 1000 : 0;
  if (seconds != previousTimerSecond) {
    previousTimerSecond = seconds;
    Serial.printf("Synchronized timer: %02d:%02d\n", seconds / 60, seconds % 60);
  }
  if (seconds == 0) {
    syncTimerRunning = false;
    clearUserInput();
  }
}

void syncTimer(const JsonDocument& command, uint32_t requestAt, uint32_t elapsed) {
  if (!command["timer_started"].is<bool>() || !command["remaining_ms"].is<int>()) return;
  const bool running = command["game_active"].as<bool>() && command["timer_started"].as<bool>();
  const int remaining = command["remaining_ms"].as<int>();
  if (!running || remaining <= 0 || remaining > 300000) {
    if (syncTimerRunning) Serial.println("Synchronized timer ended or session released.");
    syncTimerRunning = false;
    previousTimerSecond = -1;
    return;
  }
  if (!syncTimerRunning) {
    Serial.println("Synchronized five-minute timer started.");
    previousTimerSecond = -1;
  }
  syncTimerRunning = true;
  // Estimate server sample time at the request midpoint; refresh each response.
  syncTimerDeadline = requestAt + elapsed / 2 + static_cast<uint32_t>(remaining);
  printSyncTimer();
}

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
    Serial.printf("Wi-Fi network: SSID=[%s] gateway=%s subnet=%s RSSI=%ld dBm\n",
                  WiFi.SSID().c_str(), WiFi.gatewayIP().toString().c_str(),
                  WiFi.subnetMask().toString().c_str(), static_cast<long>(WiFi.RSSI()));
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

// Keep only the newest right-wheel speed; the UART task applies its timeout.
void setJoystickSpeed(int percent) {
  if (percent > 100) percent = 100;
  if (percent < -100) percent = -100;
  const uint32_t receivedAt = millis();
  portENTER_CRITICAL(&commandMux);
  joystickPercent = percent;
  joystickAt = receivedAt;
  portEXIT_CRITICAL(&commandMux);
}

// The Wi-Fi callback only copies the newest packet. Parsing runs in the UART task.
void onJoystickPacket(const esp_now_recv_info_t *info, const uint8_t *data, int length) {
  (void)info;
  if (data == nullptr || length < 12 || length >= static_cast<int>(sizeof(joystickPacket)) ||
      data[0] != 'J' || data[1] != ',' || data[length - 1] != '\n') return;
  portENTER_CRITICAL(&joystickPacketMux);
  memcpy(joystickPacket, data, length);
  joystickPacket[length] = '\0';
  joystickPacketAt = millis();
  joystickPacketPending = true;
  portEXIT_CRITICAL(&joystickPacketMux);
}

void pollJoystickPacket() {
  char packet[sizeof(joystickPacket)];
  uint32_t receivedAt;
  portENTER_CRITICAL(&joystickPacketMux);
  const bool pending = joystickPacketPending;
  if (pending) {
    memcpy(packet, joystickPacket, sizeof(packet));
    receivedAt = joystickPacketAt;
    joystickPacketPending = false;
  }
  portEXIT_CRITICAL(&joystickPacketMux);
  if (!pending || millis() - receivedAt >= JOYSTICK_STALE_MS) return;

  unsigned long sequence;
  int x, y, sw, right, used = 0;
  if (sscanf(packet, "J,%lu,%d,%d,%d,%d%n", &sequence, &x, &y, &sw, &right, &used) != 5 ||
      used <= 0 || packet[used] != '\n' || packet[used + 1] != '\0' ||
      x < 0 || x > 4095 || y < 0 || y > 4095 ||
      (sw != 0 && sw != 1) || right < -100 || right > 100 ||
      (sw == 1 && right != 0)) return;

  const uint32_t now = millis();
  const uint32_t nextSequence = static_cast<uint32_t>(sequence);
  if (haveJoystickSequence && now - lastJoystickAcceptedAt < JOYSTICK_STALE_MS &&
      static_cast<int32_t>(nextSequence - lastJoystickSequence) <= 0) return;
  lastJoystickSequence = nextSequence;
  lastJoystickAcceptedAt = now;
  haveJoystickSequence = true;
  setJoystickSpeed(right);
  static uint32_t lastLog = 0;
  if (now - lastLog >= 1000) {
    lastLog = now;
    const char* direction = right > 0 ? "forward" : right < 0 ? "backward" : "stop";
    Serial.printf("ESP2 joystick: %s switch:%s right=%d\n",
                  direction, sw == 1 ? "on" : "off", right);
  }
}

bool startJoystickEspNow() {
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW initialization failed.");
    return false;
  }
  if (esp_now_register_recv_cb(onJoystickPacket) != ESP_OK) {
    esp_now_deinit();
    Serial.println("ESP-NOW receiver registration failed.");
    return false;
  }
  Serial.printf("ESP-NOW joystick receiver ready on channel %ld\n",
                static_cast<long>(WiFi.channel()));
  return true;
}

void setUserInput(int input, uint32_t deadline) {
  portENTER_CRITICAL(&commandMux);
  const bool changed = input != userInput;
  userInput = input;
  commandDeadline = deadline;
  portEXIT_CRITICAL(&commandMux);
  if (!changed) return;
  if (input == 1) Serial.println("User input: W (forward)");
  else if (input == -1) Serial.println("User input: S (reverse)");
  else Serial.println("User input: STOP");
}

void clearUserInput() {
  setUserInput(0, 0);
}

// Two bits per wheel: 0=stop, 1=forward, 2=reverse.
uint8_t motorDirection(int value) {
  return value > 0 ? 1 : value < 0 ? 2 : 0;
}

// This task keeps the MCXC link moving even while an HTTP request is slow.
void mcxcUartTask(void *parameter) {
  uint32_t lastCommand = 0;
  (void)parameter;
  for (;;) {
    pollJoystickPacket();
    pollSensorTelemetry();
    const uint32_t now = millis();
    if (now - lastCommand >= UART_COMMAND_MS) {
      int leftInput, rightSpeed;
      uint32_t leftDeadline, rightAt;
      lastCommand = now;
      portENTER_CRITICAL(&commandMux);
      leftInput = userInput;
      leftDeadline = commandDeadline;
      rightSpeed = joystickPercent;
      rightAt = joystickAt;
      portEXIT_CRITICAL(&commandMux);

      const bool browserFresh = leftDeadline != 0 &&
                                static_cast<int32_t>(now - leftDeadline) < 0;
      const bool joystickFresh = now - rightAt < JOYSTICK_STALE_MS;
      const bool gameEnded = sensorGameEndedNow();
      const int left = browserFresh && !gameEnded ? leftInput : 0;
      const int right = browserFresh && joystickFresh && !gameEnded ? rightSpeed : 0;
#if SENSOR_UART_RX_PIN >= 0 && SENSOR_UART_TX_PIN >= 0
      const uint8_t command = MOTOR_COMMAND_FLAG |
                              (motorDirection(left) << 2) | motorDirection(right);
      Serial1.write(command);
#endif
    }
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

void exchange() {
  static bool failureLogged = false;
  static int lastFailureStatus = 0;
  static bool lastWasSlow = false;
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
  appendSensorTelemetry(sample);
  String body;
  serializeJson(sample, body);

  WiFiClient client;
  HTTPClient http;
  // Allow TCP enough time to connect; stale command responses are still
  // rejected below using MAX_ROUND_TRIP_MS and the server's command lease.
  http.setConnectTimeout(1500);
  http.setTimeout(1000);
  http.setReuse(false);
  const String url = String(SERVER_URL) + "/api/robots/" + CAR_ID + "/telemetry";
  if (!http.begin(client, url)) { clearUserInput(); return; }
  http.addHeader("Content-Type", "application/json");
  http.addHeader("Authorization", String("Bearer ") + ROBOT_TOKEN);
  const uint32_t requestAt = millis();
  const int status = http.POST(body);
  String response;
  if (status == HTTP_CODE_OK) response = http.getString();
  const uint32_t elapsed = millis() - requestAt;
  http.end();
  if (status != HTTP_CODE_OK || elapsed > MAX_ROUND_TRIP_MS) {
    clearUserInput();
    const bool wasSlow = status == HTTP_CODE_OK;
    if (!failureLogged || status != lastFailureStatus || wasSlow != lastWasSlow) {
      Serial.printf("Telemetry failed: HTTP=%d elapsed=%lu ms URL=%s\n",
                    status, static_cast<unsigned long>(elapsed), url.c_str());
      if (status < 0) Serial.printf("Transport error: %s\n", HTTPClient::errorToString(status).c_str());
      else if (status == 401) Serial.println("Server rejected ROBOT_TOKEN; it must match the server token.");
      else if (wasSlow) Serial.println("Server replied, but exceeded the 250 ms command deadline.");
    }
    failureLogged = true;
    lastFailureStatus = status;
    lastWasSlow = wasSlow;
    return;
  }
  if (failureLogged) Serial.println("Telemetry restored.");
  failureLogged = false;

  JsonDocument command;
  if (deserializeJson(command, response) || !command["left"].is<int>() ||
      !command["ttl_ms"].is<int>() || !command["game_active"].is<bool>()) {
    clearUserInput(); return;
  }
  syncTimer(command, requestAt, elapsed);
  const int input = command["left"].as<int>();
  const int ttl = command["ttl_ms"].as<int>();
  if (input < -1 || input > 1 || ttl <= 0 || ttl > static_cast<int>(MAX_LEASE_MS) ||
      !command["game_active"].as<bool>() || millis() - requestAt >= static_cast<uint32_t>(ttl)) {
    clearUserInput(); return;
  }
  setUserInput(input, requestAt + static_cast<uint32_t>(ttl));
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  pinMode(TEST_INPUT_PIN, INPUT_PULLUP);
  beginSensorTelemetry();
  if (xTaskCreate(mcxcUartTask, "mcxc_uart", 4096, nullptr, 2, nullptr) != pdPASS)
    Serial.println("MCXC UART task creation failed.");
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
  printSyncTimer();
  portENTER_CRITICAL(&commandMux);
  const uint32_t deadline = commandDeadline;
  portEXIT_CRITICAL(&commandMux);
  if (deadline != 0 && static_cast<int32_t>(now - deadline) >= 0) clearUserInput();
  if (sensorGameEndedNow()) clearUserInput();
  if (WiFi.status() != WL_CONNECTED) {
    if (espNowReady) {
      esp_now_deinit();
      espNowReady = false;
      Serial.println("ESP-NOW receiver stopped after Wi-Fi loss.");
    }
    clearUserInput();
    syncTimerRunning = false;
    previousTimerSecond = -1;
    if (now - lastWifiAttempt >= WIFI_ATTEMPT_MS) {
      lastWifiAttempt = now;
      Serial.printf("Still waiting for Wi-Fi (status=%d); retrying [%s]\n",
                    static_cast<int>(WiFi.status()), WIFI_SSID);
      // Cancel a pending connection before beginning the next attempt.
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    }
  } else if (now - lastPost >= UPDATE_MS) {
    if (!espNowReady && (lastEspNowAttempt == 0 || now - lastEspNowAttempt >= ESPNOW_RETRY_MS)) {
      lastEspNowAttempt = now;
      espNowReady = startJoystickEspNow();
    }
    lastWifiAttempt = now;
    lastPost = now;
    exchange();
  }
  delay(1);
}
