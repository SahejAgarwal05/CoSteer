# ESP32_2 joystick sender

This Arduino sketch reads the local joystick and broadcasts its latest reading
over ESP-NOW every 50 ms. ESP32_2 and ESP32_1 must join the same 2.4 GHz
hotspot so both use the same Wi-Fi channel. ESP32_1 still needs an ESP-NOW
receiver; its current `setJoystickSpeed(int percent)` function is the handoff
for the `right` value in the packet.

## Wiring

| Joystick pin | ESP32-S2-MINI-1 |
| --- | --- |
| GND | GND |
| 5V or VCC | 3V3 (not 5 V) |
| VRx | GPIO1 |
| VRy | GPIO2 |
| SW | GPIO4 |

Copy `config.example.h` to `config.h` and enter the same hotspot name and
password used by ESP32_1. Keep the joystick centered when ESP32_2 starts; it
measures the Y-axis center during the first 160 ms. Push Y forward/backward to
request a right-wheel speed from -60 to +60 percent. The dead zone is 250 ADC
counts. Pressing SW sends zero speed. If direction is reversed, set
`JOYSTICK_FORWARD_HIGH` to `false` in `config.h`.

The newline-terminated payload is `J,seq,x,y,sw,right`, for example
`J,42,2048,3072,0,30`. `x` and `y` are 12-bit ADC readings, `sw` is 1 when
pressed, and `right` is signed percent. The sender uses broadcast ESP-NOW, so
the receiver should accept only this packet format and ignore other traffic.
ESP32_1 should treat packets older than its 300 ms joystick timeout as zero.

Open Serial Monitor at 115200 baud to check calibration, Wi-Fi channel,
readings, and send errors. A successful `esp_now_send()` call only confirms
the packet was queued locally; delivery needs a receiving ESP32_1 sketch.
