#pragma once
// Copy to config.h, then edit. Keep config.h out of Git.
constexpr char WIFI_SSID[] = "Sahej's iPhone";
constexpr char WIFI_PASSWORD[] = "";
// Use the server computer's LAN IPv4 address, not localhost. No trailing slash.
constexpr char SERVER_URL[] = "http://192.168.1.10:8080";
// Must match ROBOT_TOKEN on the C++ server (at least 16 characters).
constexpr char ROBOT_TOKEN[] = "replace-with-a-long-random-secret";
// MUST be different on each ESP32, e.g. car-01, car-02, car-03.
// The website shows this ID so users can choose their robot.
// Allowed: letters, digits, underscores, hyphens (up to 48 characters).
constexpr char CAR_ID[] = "car-01";
constexpr char CAR_NAME[] = "Robot car 01";
// Preliminary test: GPIO18 is also the server's timer-start input.
// Leave disconnected for HIGH (1), or connect it to GND for LOW (0).
constexpr int TEST_INPUT_PIN = 18;

// ESP32-S2-MINI-1: GPIO1/2 are ADC1 inputs; GPIO4 reads SW with a pull-up.
// Power the joystick from 3V3, not 5 V; VRx/VRy must stay <= 3.3 V.
constexpr int JOYSTICK_X_PIN = 1;
constexpr int JOYSTICK_Y_PIN = 2;
constexpr int JOYSTICK_SW_PIN = 4;

// Optional MCX sensor input. Leave RX at -1 to test via USB Serial Monitor.
// Choose free pins for your board. Do not share the joystick, TEST_INPUT_PIN,
// or USB Serial pins.
// Add these #defines to your existing config.h when ready; do not replace credentials.
#define SENSOR_UART_RX_PIN -1
#define SENSOR_UART_TX_PIN -1
#define SENSOR_UART_BAUD 115200
