#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <cstring>

#if __has_include("config.h")
#include "config.h"
#else
#include "config.example.h"
#endif

// ESP32_2 broadcasts the latest joystick reading to ESP32_1 on the hotspot channel.
// The two boards must be connected to the same 2.4 GHz Wi-Fi network.
constexpr uint32_t SAMPLE_MS = 50;
constexpr uint32_t WIFI_RETRY_MS = 5000;
constexpr uint32_t PRINT_MS = 500;
constexpr int ADC_MAX = 4095;
constexpr int DEAD_ZONE = 250;
constexpr int MAX_SPEED_PERCENT = 60;
const uint8_t BROADCAST_MAC[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

bool espNowReady = false;
uint32_t lastSample = 0;
uint32_t lastWifiRetry = 0;
uint32_t lastPrint = 0;
uint32_t sequenceNumber = 0;
int yCenter = 2048;

int readAverage(int pin) {
  int total = 0;
  for (int i = 0; i < 4; i++) total += analogRead(pin);
  return total / 4;
}

int yToSpeed(int y) {
  const int offset = y - yCenter;
  if (abs(offset) <= DEAD_ZONE) return 0;
  const int span = offset > 0 ? ADC_MAX - yCenter : yCenter;
  const int available = max(1, span - DEAD_ZONE);
  int speed = (abs(offset) - DEAD_ZONE) * MAX_SPEED_PERCENT / available;
  if (speed > MAX_SPEED_PERCENT) speed = MAX_SPEED_PERCENT;
  if (offset < 0) speed = -speed;
  return JOYSTICK_FORWARD_HIGH ? speed : -speed;
}

void calibrateCenter() {
  // Leave the joystick at rest during startup.
  int total = 0;
  for (int i = 0; i < 32; i++) {
    total += analogRead(JOYSTICK_Y_PIN);
    delay(5);
  }
  yCenter = total / 32;
  Serial.printf("Joystick Y center: %d\n", yCenter);
}

bool startEspNow() {
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW initialization failed");
    return false;
  }
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, BROADCAST_MAC, sizeof(BROADCAST_MAC));
  peer.channel = 0;  // Use the channel selected by the hotspot.
  peer.encrypt = false;
  if (esp_now_add_peer(&peer) != ESP_OK) {
    Serial.println("ESP-NOW broadcast peer setup failed");
    esp_now_deinit();
    return false;
  }
  Serial.printf("ESP-NOW ready on Wi-Fi channel %ld\n", static_cast<long>(WiFi.channel()));
  return true;
}

void setup() {
  Serial.begin(115200);
  pinMode(JOYSTICK_SW_PIN, INPUT_PULLUP);
  analogReadResolution(12);
  analogSetPinAttenuation(JOYSTICK_X_PIN, ADC_11db);
  analogSetPinAttenuation(JOYSTICK_Y_PIN, ADC_11db);
  calibrateCenter();

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  if (WIFI_SSID[0] == '\0') {
    Serial.println("Set WIFI_SSID and WIFI_PASSWORD in esp32_2/config.h");
    return;
  }
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  lastWifiRetry = millis();
  Serial.println("Connecting to the hotspot shared with ESP32_1...");
}

void loop() {
  const uint32_t now = millis();
  if (WiFi.status() != WL_CONNECTED) {
    if (espNowReady) {
      esp_now_deinit();
      espNowReady = false;
      Serial.println("Wi-Fi lost; ESP-NOW stopped");
    }
    if (WIFI_SSID[0] != '\0' && now - lastWifiRetry >= WIFI_RETRY_MS) {
      lastWifiRetry = now;
      WiFi.reconnect();
    }
  } else if (!espNowReady) {
    espNowReady = startEspNow();
  }

  if (now - lastSample >= SAMPLE_MS) {
    lastSample = now;
    const int x = readAverage(JOYSTICK_X_PIN);
    const int y = readAverage(JOYSTICK_Y_PIN);
    const bool pressed = digitalRead(JOYSTICK_SW_PIN) == LOW;
    const int rightSpeed = pressed ? 0 : yToSpeed(y);

    // Text packet keeps the receiver interface simple: J,seq,x,y,sw,right\n
    char packet[48];
    const int length = snprintf(packet, sizeof(packet), "J,%lu,%d,%d,%d,%d\n",
                                static_cast<unsigned long>(sequenceNumber++),
                                x, y, pressed ? 1 : 0, rightSpeed);
    if (espNowReady && length > 0 && length < static_cast<int>(sizeof(packet))) {
      if (esp_now_send(BROADCAST_MAC, reinterpret_cast<const uint8_t *>(packet),
                       length) != ESP_OK) {
        Serial.println("ESP-NOW send failed");
      }
    }
    if (now - lastPrint >= PRINT_MS) {
      lastPrint = now;
      const char* direction = rightSpeed > 0 ? "forward" : rightSpeed < 0 ? "backward" : "stop";
      Serial.printf("ESP2 joystick: %s switch:%s right=%d Wi-Fi=%s channel=%ld\n",
                    direction, pressed ? "on" : "off", rightSpeed,
                    WiFi.status() == WL_CONNECTED ? "connected" : "offline",
                    WiFi.status() == WL_CONNECTED ? static_cast<long>(WiFi.channel()) : 0L);
    }
  }
  delay(1);
}
