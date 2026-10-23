# ESP32 preliminary test

Open **esp32_1.ino** in Arduino IDE. Install the Espressif ESP32 board package and **ArduinoJson 7**. Copy `config.example.h` to `config.h` and set Wi-Fi credentials, server LAN URL, matching robot token, and device ID.

The sketch does two things:

- Reads `TEST_INPUT_PIN` (default **GPIO 27**) with `digitalRead()` and sends its `0`/`1` state to the C++ server every 100 ms.
- Receives the website's W/S/STOP command in the server response and prints changes to USB Serial Monitor at **115200 baud**.

The input is configured as `INPUT_PULLUP`. On a classic ESP32 DevKit, leave GPIO 27 disconnected to read **1**, or connect GPIO 27 to **GND** to read **0**. Choose an input pin that supports pull-up on your board. Use 3.3 V logic.

Start the server, upload the sketch, select your device on the website, and hold W/S to check command reception. Toggle the pin connection and watch the HIGH/LOW reading on the website. The page shows the server command; Serial Monitor shows what the ESP32 received.

There is no motor driving, UART connection to another controller, wheel-speed calculation, or ultrasonic measurement in this preliminary sketch. Right-wheel control can be added later.
