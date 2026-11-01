# Robot car preliminary test

For this test, the ESP32 receives the website's **W / S / STOP** input and sends the result of `digitalRead()` on **one GPIO pin**. Received commands are printed in the ESP32's USB Serial Monitor. The website displays the pin number, its `0`/`1` reading, and the current server command.

## Start the C++ server

Requires a C++17 compiler and Make. Dependencies are vendored.

```sh
cd server
make
export ROBOT_TOKEN='replace-with-your-own-random-secret'
./build/robot_server
```

Open `http://localhost:8080`. On other devices use `http://<server-LAN-IP>:8080`. Optional environment variables: `HOST` (default `0.0.0.0`), `PORT` (default `8080`), and `WEB_ROOT` (default bundled `server/public`). CMake is also supported.

## Set up the ESP32

1. Install the Espressif **esp32** board package and **ArduinoJson 7** in Arduino IDE.
2. Copy `esp32_1/config.example.h` to `esp32_1/config.h`. Set Wi-Fi credentials, `SERVER_URL` to the server computer's LAN address, and `ROBOT_TOKEN` to match the server. Give each ESP32 a unique `CAR_ID`.
3. Open [esp32_1/esp32_1.ino](esp32_1/esp32_1.ino), select your ESP32 board and port, and upload.
4. Open Serial Monitor at **115200 baud**. Connect to the device on the website, then hold **W** or **S**. Serial Monitor prints the received command; releasing the key prints STOP.
5. By default **GPIO 18** uses `INPUT_PULLUP`: leave it disconnected for **HIGH / 1**, or connect it to **GND** for **LOW / 0**. The reading updates on the website about ten times per second. This pin also matches the server's timer-start condition. Change `TEST_INPUT_PIN` and the server condition together if needed.

This version has no motor output, MCX serial connection, encoder calculation, or ultrasonic code. The local joystick is sampled for a future right-wheel command, but it does not yet drive a motor. The example GPIO assignments target an ESP32-S2-MINI-1 and use 3.3 V logic; see `esp32_1/README.md` for joystick wiring.

## Protocol

### Multiple robots and users

Run one server for all ESP32s. Give each ESP32 a different `CAR_ID` (`car-01`, `car-02`, etc.) in its `config.h`; they use the same server URL and robot token. The website lists each device's name, ID, and availability automatically when it sends telemetry.

Each user opens the website on their own browser/device and selects **Connect & start** on the ESP32 they want. One player reserves each ESP32, and other users can simultaneously choose different ESP32s. Commands, pin readings, and session tokens are stored separately for every robot. A token for one robot cannot control or release another. **Stop & end game** releases the selected device so another user can choose it; the original user can then select a different available device.

To test two virtual ESP32s, run these in separate terminals with the server's `ROBOT_TOKEN` exported:

```sh
python3 server/simulate_car.py --id car-01
```

```sh
python3 server/simulate_car.py --id car-02
```

Open two browser windows, connect each to a different ID, and check that their inputs stay separate. Users are browser sessions in this preliminary version; accounts/login are not implemented.

### HTTP messages

The ESP32 posts to `/api/robots/{id}/telemetry` every 100 ms, using `Authorization: Bearer <ROBOT_TOKEN>`:

```json
{"name":"Car 01","boot_id":"unique-per-boot","digital_pin":18,"digital_value":1}
```

The response contains the current user input (`left`: `1` = W, `-1` = S, `0` = STOP):

```json
{"left":1,"ttl_ms":300,"game_active":true,"timer_started":true,"remaining_ms":300000}
```

`GET /api/cars` lists devices and their latest readings. The browser reserves a device with `POST /api/cars/{id}/start`, receives a session token, and sends `{"left":1,"seq":0}` to `/api/cars/{id}/control` with `X-Session-Token`. The sequence increases on each request. `POST /api/cars/{id}/stop` ends the session using the same token.

One player may reserve each device. After a browser reserves a device, the synchronized five-minute timer waits until an authenticated W command overlaps a fresh GPIO 18 HIGH sample. It starts once per session and keeps counting when W is released or the pin goes LOW. The server is the time authority: the website displays its remaining time, and the ESP32 refreshes a local countdown from each telemetry response and prints MM:SS in Serial Monitor. Network latency introduces a small display offset; synchronization is approximate, not cycle-exact. Stopping, disconnecting, rebooting, or the robot game-ended signal releases the session; a new session must satisfy the trigger again. The server clears commands after 600 ms without browser updates, releases sessions after 3 seconds of inactivity, and marks devices offline after 1.5 seconds without telemetry. The ESP32 clears its received input on request failures, Wi-Fi loss, or command-lease expiry. The page's command display shows server state; Serial Monitor confirms receipt on the ESP32.

This is a trusted-LAN test with no user accounts. Robot telemetry uses a shared token. Public deployment needs HTTPS and user authentication.

## Test without hardware

With the same `ROBOT_TOKEN` in a second terminal:

```sh
python3 server/simulate_car.py
```

The simulator toggles a virtual GPIO 27 reading once per second and prints received W/S/STOP transitions.

Run server checks with `make -C server test`. They cover pin readings and validation, simultaneous reservations, session authorization, input ordering, timeouts, reboots, game duration, and HTTP routes. ESP32 compilation/upload and physical GPIO behavior require Arduino IDE and hardware.

Dependencies: [cpp-httplib v0.18.1](https://github.com/yhirose/cpp-httplib/tree/v0.18.1) and [nlohmann/json v3.11.3](https://github.com/nlohmann/json/tree/v3.11.3), both MIT; license files are in `server/vendor/`. Firmware uses ArduinoJson 7.
