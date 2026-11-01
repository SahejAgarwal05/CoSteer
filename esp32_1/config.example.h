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
// Preliminary test: read this GPIO using INPUT_PULLUP.
// Leave disconnected for HIGH (1), or connect it to GND for LOW (0).
constexpr int TEST_INPUT_PIN = 18;

// ESP32-S2-MINI-1 UART1 to MCXC444 UART2. Cross TX/RX and join grounds.
// Set RX to -1 to use USB Serial sensor input for a test without the MCXC.
// Check that these GPIOs are exposed and unused on your specific carrier board.
#define SENSOR_UART_RX_PIN 21
#define SENSOR_UART_TX_PIN 17
#define SENSOR_UART_BAUD 115200
