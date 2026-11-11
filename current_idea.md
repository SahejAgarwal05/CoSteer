# Current implementation: two-player robot car

Two people steer one robot car through a maze, each controlling one wheel. A browser player holds W/S (or the on-screen buttons) for the left wheel. An on-site player moves a joystick connected to ESP32_2 for the right wheel. ESP32_1 combines the commands, exchanges data with the MCXC444 over UART, and posts telemetry to a C++ server that serves the browser dashboard.

## Motivation for RTOS

- We used RTOS because the car must meet different sensor, motor, and communication deadlines at the same time. A single polling loop or interrupt-driven queues would still leave us to coordinate slow reads and network waits ourselves; RTOS tasks, priorities, and synchronization keep control responsive while that work continues.
- The MCXC444 samples odometry every 10 ms, updates motors every 20 ms, and handles slower sensors and telemetry every 100 ms. RTOS priorities and delays balance these rates while keeping motor outputs and safety stops responsive. Polling all work in one loop would let slower reads delay control; doing the work in interrupts would make those interrupts too long. Queues keep ISRs brief, and a mutex protects shared state.
- ESP32_1 must keep accepting joystick packets, reading MCXC telemetry, and sending motor commands every 50 ms while HTTP requests may stall. Its separate FreeRTOS UART task keeps that control path active during network waits; critical sections and a mutex protect shared data.

## Control and data flow

```text
Browser W/S -> LAN server -> HTTP response -> ESP32_1 --UART motor byte--> MCXC444 -> two motors
ESP32_2 joystick --------ESP-NOW--------> ESP32_1
Browser dashboard <- LAN server <- HTTP telemetry <- ESP32_1 <-UART JSON-- MCXC444 sensors
```

- The browser reserves one available car with a session token. Each car has its own state; several cars can be used by different browser players at once. The server accepts only ordered, authenticated left-wheel commands. The browser sends held W/S/STOP about every 100 ms and polls car state about every 250 ms.
- ESP32_2 joins the same 2.4 GHz hotspot as ESP32_1. Every 50 ms it reads joystick X/Y and switch, maps Y to signed right-wheel speed (up to 60% with a dead zone), and broadcasts `J,seq,x,y,sw,right\n` over ESP-NOW. Pressing the switch sends zero. ESP32_1 validates packet fields and sequence, keeps the newest packet, and treats right-wheel data older than 300 ms as STOP. X is transmitted but does not steer.
- ESP32_1 posts robot identity, its test GPIO reading, and MCXC telemetry to `/api/robots/{CAR_ID}/telemetry` about every 100 ms. The server returns the current left command, a short lease, game status, and remaining time. The dedicated `mcxcUartTask` keeps UART exchange running while an HTTP request is slow.
- ESP32_1 sends one binary motor-command byte to the MCXC every 50 ms. Bit 7 marks the command; bits 3-2 encode left direction and bits 1-0 encode right direction (`0` stop, `1` forward, `2` reverse). Joystick magnitude is reduced to direction, so each moving wheel is commanded at 100% PWM in the current MCXC code. A stale browser command, stale joystick packet, reported game end, failed HTTP exchange, or Wi-Fi loss stops the relevant control path. The MCXC also stops its motors after 250 ms without a valid UART command.
- The MCXC transmits newline-terminated JSON at 115200 baud about every 100 ms: `distance_cm`, `bearing_deg`, `displacement_cm`, `displacement_bearing_deg`, `collided`, `collision_count`, and `game_ended`. ESP32_1 validates complete frames, stores the latest sample under a mutex, and sends unavailable or stale measurements as `null` rather than zero. The dashboard shows these values and the server timer.

## MCXC444 sensors, actuators, and RTOS

- Polled ultrasonic range sensor: distance to an obstacle or wall.
- Polled MPU6050 gyro: heading from the starting orientation. Hall pulse counts and the configured wheel diameter provide dead-reckoned displacement and direction from the start. The two Hall sensors are interrupt driven; the GPIO ISR increments their pulse counts.
- Polled onboard FXLS8974CF accelerometer: horizontal jolts. Collision detection combines jolts with Hall pulse slowdown or stall; a sufficiently hard jolt also counts. A collision increments `collision_count`, sets `collided` until movement is detected, and sends an event for the buzzer.
- Actuators: left and right gearmotors, onboard RGB LED, and external active buzzer. The LED is green initially and for the first half of a game, blinks yellow in the second half, and blinks red when the game ends or a required sensor fails. The buzzer responds to collision, finish, and fault events.
- Five FreeRTOS tasks: `sensorTask` (ultrasonic, priority 1), `motorTask` (commands, motor outputs, game timer, priority 2), `feedbackTask` (LED and buzzer, priority 2), `telemetryTask` (UART JSON, priority 1), and `odometryTask` (gyro, Hall pulses, accelerometer, collision logic, priority 3). Tasks use delays or a blocking queue receive to yield.
- `commandQueue` is a one-item latest-command mailbox from the UART receive ISR to `motorTask`. `eventQueue` carries collision, finish, and fault events to `feedbackTask`. `stateMutex` protects shared sensor/game state. The Hall GPIO ISR only counts pulses; `odometryTask` takes and resets the counts inside a critical section. Preemption and time slicing are enabled in the MCXC FreeRTOS configuration.
- The MCXC starts its own five-minute game timer on the first fresh nonzero motor command when required sensors are healthy. It stops the motors and latches `game_ended` when that timer expires. Board SW3 can run both motors as a bench test before the first valid UART command arrives.

## Server and browser

- The C++ server keeps car, telemetry, command, and session state in memory. It serves the dashboard and REST endpoints for listing cars, starting a session, sending left-wheel commands, stopping a session, and receiving robot telemetry.
- The server's five-minute timer starts when an authenticated W command overlaps a fresh HIGH reading from ESP32_1 GPIO 18. It counts down independently of the MCXC timer. The browser and ESP32_1 display the server's remaining time; the MCXC reports its own `game_ended` state.
- The server clears a left command after 600 ms without a browser update, releases an idle session after 3 seconds, and treats a car as offline after 1.5 seconds without telemetry. A new ESP32 boot ID or MCXC game-end signal also releases its session. The browser stops controls when its tab is hidden or the connection ends.

## Current source files

- `mcxc_project/source/mcxc_project.c`: MCXC sensors, motors, ISRs, FreeRTOS tasks, UART protocol, collision and game logic.
- `esp32_1/esp32_1.ino` and `esp32_1/sensor_telemetry.h`: Wi-Fi, REST telemetry, ESP-NOW receiver, UART command task, and validated MCXC telemetry.
- `esp32_2/esp32_2.ino`: joystick sampling and ESP-NOW sender.
- `server/main.cpp`, `server/game.hpp`, and `server/public/`: REST server, in-memory game state, and browser dashboard.
