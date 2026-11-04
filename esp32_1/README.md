# ESP32 sensor telemetry

Install the Espressif ESP32 board package and ArduinoJson 7. Copy `config.example.h` to `config.h` for a new device; keep an existing config.h and its Wi-Fi/server credentials. Upload `esp32_1.ino` with `sensor_telemetry.h` in the same sketch folder.

The ESP32 posts telemetry every 100 ms and receives W/S/STOP commands in the HTTP response. A separate Arduino FreeRTOS task exchanges UART packets with the MCXC444, so slow HTTP requests do not hold up the UART link. Existing GPIO input and Wi-Fi diagnostics are retained.

## Test sensor data over USB

For this USB-only test, set `SENSOR_UART_RX_PIN` to `-1` in `config.h`, then open Serial Monitor at 115200 baud and select Newline (or Both NL & CR). Send one complete JSON object per line:

```json
{"distance_cm":25.4,"left_rpm":90,"right_rpm":85.5,"game_ended":false}
```

Send samples at least every 500 ms for continuous readings. The dashboard shows distance in cm and unsigned wheel speed in RPM. Zero means an actual zero measurement; use null for an unavailable reading. Measurements expire to null after 1 second without a valid sample. No sensor readings are fabricated before the first sample.

To end the current game, send:

```json
{"distance_cm":12,"left_rpm":0,"right_rpm":0,"game_ended":true}
```

The ESP32 clears its received command, and the next telemetry exchange ends the server session, invalidates the player's token, and returns STOP. Keep the end signal true until the hardware is ready for a new game. Send a complete sample with game_ended false to permit another game. Missing/invalid samples do not reset the ESP32's latched end signal. Before any input, game_ended defaults to false; it is a robot-reported signal, separate from the server's game_active session status.

## Two-way UART with the MCXC444

For the current ESP32-S2-MINI-1 configuration, wire MCXC PTE22 (UART2 TX, J4-5) to ESP32_1 GPIO21 (UART1 RX), and ESP32_1 GPIO17 (UART1 TX) to MCXC PTE23 (UART2 RX, J4-7). Connect grounds. Use 3.3 V signals and 115200 baud, 8N1. The pins are defined in `config.h`; `config.example.h` shows the defaults. USB `Serial` remains for diagnostics.

Every 50 ms ESP32_1 sends one binary motor command byte to the MCXC. Bit 7 is set to mark a command; bits 6–4 must be zero; bits 3–2 encode the laptop player's left wheel and bits 1–0 encode the joystick player's right wheel. Each two-bit direction is `00` stop, `01` forward, or `10` reverse; `11` is invalid. For example, `0x80` stops both wheels and `0x86` drives the left wheel forward and the right wheel in reverse. There is no newline. The MCXC sets 100% PWM duty for either nonzero direction. If the motor driver enable pins are tied to 5 V, leave the MCXC PWM outputs disconnected from those pins; the direction pins then control movement.

ESP32_1 receives ESP-NOW joystick packets from ESP32_2 and converts the sign of their `right` speed to a right-wheel direction. The joystick X reading is not used for motor control. The laptop's W/S/STOP command becomes the left-wheel direction. Joystick values older than 300 ms are treated as stop. If the browser command lease expires or the MCXC reports game end, both directions are sent as stop. The MCXC also stops both wheels if it receives no valid command for 250 ms. Board SW3 remains a hold-to-run bench test only until the first valid UART command arrives.

ESP32_2 sends `J,seq,x,y,sw,right\n` every 50 ms on the hotspot channel. ESP32_1 accepts only complete packets with valid ADC values, switch state, speed, and a newer sequence number. After a sender reboot or radio interruption, sequence tracking resets when the previous joystick command becomes stale. Both boards must join the same 2.4 GHz hotspot. Open ESP32_1 Serial Monitor at 115200 baud to see its ESP-NOW channel and a joystick reading about once per second. The sender broadcasts without encryption, so use a trusted radio environment for this version.

Every 100 ms the MCXC sends a newline-terminated JSON sample containing `distance_cm`, `left_rpm`, `right_rpm`, and `game_ended`. ESP32_1 forwards these fields in its existing HTTP telemetry request. A failed sensor reading is sent as `null`; the dashboard does not invent a zero reading.

The MCXC measures distance and calculates RPM from its Hall pulse counts. Set `PULSES_PER_REV` in the MCXC source to the measured pulses per wheel revolution before trusting the RPM values. The present motor and sensor pin map is provisional and must be checked against the physical modules.

The MCXC currently latches game end until it is rebooted. The USB-only JSON test can clear `game_ended` with a later false sample.

Complete frames are bounded to 255 bytes. Oversized frames are discarded through their newline; malformed frames are ignored without changing the last sample. All three numeric fields and a boolean game_ended are required on serial input. Numeric ranges are 0–1000 cm and 0–100000 RPM.

## Server protocol

POST /api/robots/{CAR_ID}/telemetry with Authorization: Bearer <ROBOT_TOKEN>:

```json
{"name":"Robot car 01","boot_id":"unique-per-boot","digital_pin":18,"digital_value":1,"distance_cm":25.4,"left_rpm":90,"right_rpm":85.5,"game_ended":false}
```

The server accepts legacy GPIO-only payloads, as well as sensor-only payloads without the optional digital_pin/digital_value pair. Numeric sensor fields may be absent/null. The response remains {"left":1,"ttl_ms":300,"game_active":true}. GET /api/cars exposes the latest readings and robot end signal.

## Test without hardware

Run `make test` from server/ for state and HTTP tests. Run `python3 simulate_car.py --end-after 10` with ROBOT_TOKEN set to simulate distance, RPM and a robot-triggered game end after ten seconds of play. Restart the simulator to reset its end signal.

UART API reference: https://docs.espressif.com/projects/arduino-esp32/en/latest/api/serial.html
