#pragma once
#include <cmath>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

// Optional overrides in config.h. Without a UART RX pin, USB Serial accepts samples.
#ifndef SENSOR_UART_RX_PIN
#define SENSOR_UART_RX_PIN -1
#endif
#ifndef SENSOR_UART_TX_PIN
#define SENSOR_UART_TX_PIN -1
#endif
#ifndef SENSOR_UART_BAUD
#define SENSOR_UART_BAUD 115200
#endif

constexpr uint32_t SENSOR_STALE_MS = 1000;
JsonDocument sensorReadings;
bool sensorSeen = false;
bool sensorGameEnded = false;
uint32_t sensorReceivedAt = 0;
char sensorLine[256];
size_t sensorLineLength = 0;
bool sensorLineOverflow = false;
SemaphoreHandle_t sensorMutex = nullptr;

void beginSensorTelemetry() {
  sensorMutex = xSemaphoreCreateMutex();
  if (!sensorMutex) Serial.println("Sensor mutex creation failed.");
#if SENSOR_UART_RX_PIN >= 0
  Serial1.setRxBufferSize(1024);
  Serial1.begin(SENSOR_UART_BAUD, SERIAL_8N1, SENSOR_UART_RX_PIN, SENSOR_UART_TX_PIN);
  while (Serial1.available()) Serial1.read();
  Serial.printf("Sensor JSON input: UART1 RX GPIO %d at %d baud.\n", SENSOR_UART_RX_PIN, SENSOR_UART_BAUD);
#else
  Serial.println("Sensor JSON input: USB Serial, one JSON object per line.");
#endif
}

bool validSensorReading(const JsonDocument& doc, const char* key, double maximum,
                        double minimum = 0) {
  if (!doc[key].isNull() && !doc[key].is<double>() && !doc[key].is<int>()) return false;
  if (doc[key].isNull()) return doc[key].is<JsonVariantConst>();
  const double value = doc[key].as<double>();
  return std::isfinite(value) && value >= minimum && value <= maximum;
}

void acceptSensorLine() {
  sensorLine[sensorLineLength] = '\0';
  JsonDocument next;
  if (deserializeJson(next, sensorLine) ||
      !validSensorReading(next, "distance_cm", 1000) ||
      !validSensorReading(next, "left_rpm", 100000) ||
      !validSensorReading(next, "right_rpm", 100000) ||
      !validSensorReading(next, "gyro_z_dps", 2000, -2000) ||
      !next["game_ended"].is<bool>()) {
    Serial.println("Invalid sensor sample: expected distance_cm, left_rpm, right_rpm, "
                   "gyro_z_dps, game_ended.");
    return;
  }
  Serial.print("Received from MCXC: distancecm=");
  serializeJson(next["distance_cm"], Serial);
  Serial.print(", leftrpm=");
  serializeJson(next["left_rpm"], Serial);
  Serial.print(", rightrpm=");
  serializeJson(next["right_rpm"], Serial);
  Serial.print(", gyrozdps=");
  serializeJson(next["gyro_z_dps"], Serial);
  Serial.print(", line=");
  serializeJson(next["game_ended"], Serial);
  Serial.println();
  // A complete valid sample replaces all readings atomically.
  if (!sensorMutex) return;
  xSemaphoreTake(sensorMutex, portMAX_DELAY);
  sensorReadings = next;
  sensorGameEnded = next["game_ended"].as<bool>();
  sensorReceivedAt = millis();
  sensorSeen = true;
  xSemaphoreGive(sensorMutex);
  
}

void pollSensorTelemetry() {
#if SENSOR_UART_RX_PIN >= 0
  Stream& input = Serial1;
#else
  Stream& input = Serial;
#endif
  // Bound work per loop and discard oversized frames through their newline.
  for (unsigned count = 0; count < 512 && input.available(); ++count) {
    const char byte = static_cast<char>(input.read());
    if (byte == '\n') {
      if (!sensorLineOverflow && sensorLineLength) acceptSensorLine();
      sensorLineLength = 0;
      sensorLineOverflow = false;
    } else if (byte != '\r') {
      if (sensorLineLength < sizeof(sensorLine) - 1 && !sensorLineOverflow)
        sensorLine[sensorLineLength++] = byte;
      else sensorLineOverflow = true;
    }
  }
}

void appendSensorTelemetry(JsonDocument& sample) {
  if (!sensorMutex) return;
  xSemaphoreTake(sensorMutex, portMAX_DELAY);
  const bool fresh = sensorSeen && millis() - sensorReceivedAt < SENSOR_STALE_MS;
  for (const char* key : {"distance_cm", "left_rpm", "right_rpm", "gyro_z_dps"}) {
    if (fresh) sample[key] = sensorReadings[key];
    else sample[key] = nullptr;
  }
  // Keep the end signal latched through missing/invalid samples; reset explicitly.
  sample["game_ended"] = sensorGameEnded;
  xSemaphoreGive(sensorMutex);
}

bool sensorGameEndedNow() {
  if (!sensorMutex) return true;
  xSemaphoreTake(sensorMutex, portMAX_DELAY);
  const bool ended = sensorGameEnded;
  xSemaphoreGive(sensorMutex);
  return ended;
}
