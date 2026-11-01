# ESP32 sensor telemetry

Install the Espressif ESP32 board package and ArduinoJson 7. Copy `config.example.h` to `config.h` for a new device; keep an existing config.h and its Wi-Fi/server credentials. Upload `esp32_1.ino` with `sensor_telemetry.h` in the same sketch folder.

The ESP32 posts telemetry every 100 ms and receives W/S/STOP commands in the HTTP response. Motor output remains unimplemented. Existing GPIO input and Wi-Fi diagnostics are retained.

## Local joystick

For the **ESP32-S2-MINI-1**, connect joystick **GND to GND**, **5V/VCC to ESP32 3V3**, **VRx to GPIO1**, **VRy to GPIO2**, and **SW to GPIO4**. The label "5V" on a joystick board does not mean its analog outputs are safe for ESP32 inputs at 5 V. Keep VRx and VRy at or below 3.3 V. GPIO1 and GPIO2 are ADC1 inputs. The example pins are in `config.example.h`; copy them into an existing `config.h` without replacing its Wi-Fi credentials. GPIO34 and GPIO35 are digital-only on this module, while GPIO32 is used for flash and is not available on the module header. Check that your carrier board exposes GPIO1, GPIO2, and GPIO4 before wiring.

The joystick task samples both axes and the active-low SW button every 20 ms. VRy requests right-wheel speed from -100% to +100%; its center dead zone requests STOP. Pushing VRy toward its low-value end requests forward motion. Holding SW requests STOP. VRx is read and shown for diagnostics but does not steer a second wheel. The task keeps only the newest sample, so slow network requests cannot queue old joystick movements.

Open Serial Monitor at 115200 baud to see `Joystick VRx=... VRy=... SW=... right wheel request=...` while moving the stick. This is a local request for future motor/UART integration; the current ESP32 code still does not send motor commands to the MCXC or drive a motor pin. The existing website left-wheel control is unchanged.

## Test sensor data over USB

Open Serial Monitor at 115200 baud and select Newline (or Both NL & CR). Send one complete JSON object per line:

```json
{"distance_cm":25.4,"left_rpm":90,"right_rpm":85.5,"game_ended":false}
```

Send samples at least every 500 ms for continuous readings. The dashboard shows distance in cm and unsigned wheel speed in RPM. Zero means an actual zero measurement; use null for an unavailable reading. Measurements expire to null after 1 second without a valid sample. No sensor readings are fabricated before the first sample.

To end the current game, send:

```json
{"distance_cm":12,"left_rpm":0,"right_rpm":0,"game_ended":true}
```

The ESP32 clears its received command, and the next telemetry exchange ends the server session, invalidates the player's token, and returns STOP. Keep the end signal true until the hardware is ready for a new game. Send a complete sample with game_ended false to permit another game. Missing/invalid samples do not reset the ESP32's latched end signal. Before any input, game_ended defaults to false; it is a robot-reported signal, separate from the server's game_active session status.

## Receive samples from the MCX

Add SENSOR_UART_RX_PIN, SENSOR_UART_TX_PIN, and SENSOR_UART_BAUD defines from config.example.h to config.h. Set RX to a free pin on the actual board. Wire MCX TX to ESP32 RX and connect their grounds, using compatible 3.3 V logic. The MCX must emit the same newline-delimited JSON at the configured baud (default 115200, 8N1). This is a receive-only protocol; an ESP32 TX connection is not needed. USB Serial remains available for diagnostics when UART input is selected. Select the pins to match your hardware; none are assumed by default.

The MCX must measure distance and calculate RPM from its encoder pulse counts and actual pulses per wheel revolution. Direct ultrasonic/encoder connections to the ESP32 need an acquisition adapter using the actual sensor models and wiring; the JSON receiver itself does not measure sensors.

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
