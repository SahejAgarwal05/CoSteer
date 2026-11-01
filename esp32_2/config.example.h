#pragma once

// Copy this file to config.h and set the hotspot used by ESP32_1.
// ESP32_2 joins the same 2.4 GHz network so ESP-NOW uses its Wi-Fi channel.
constexpr char WIFI_SSID[] = "";
constexpr char WIFI_PASSWORD[] = "";

// Change to false if pushing the joystick forward produces reverse motion.
constexpr bool JOYSTICK_FORWARD_HIGH = true;

// ESP32-S2-MINI-1 joystick wiring. Connect the module's supply pin to 3V3,
// even if the module labels it 5V. Never feed 5 V into VRx, VRy, or SW.
constexpr int JOYSTICK_X_PIN = 1;
constexpr int JOYSTICK_Y_PIN = 2;
constexpr int JOYSTICK_SW_PIN = 4;
