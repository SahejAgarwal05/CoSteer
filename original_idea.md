Main idea

- multiplayer coop game => two player control robot through the maze at the same time
	- each person is controlling a different wheel => one person on-site, one person on phone
	- each person only gets one data (different handicaps) = like bombanana
	- buzzer for collision
	- led for health/time left => green for start and solid light, yellow for mid game and blinking, red for game end and blink rapidly
	- NO comms, guy on-site can see the robot and control one wheel, remote guy can only receive the sensor data and control the other wheel


- mcxc (for interfacing with the sensors/actuators):
4 sensors:
Ultrasonic sensor to detect distance from wall
Line-tracking to detect finish line
Gy-521 mpu6050 to detect gyroscopic orientation
Hall magnetic to detect wheel rotations -> distance for how far we’ve gone
joystick

3 actuators:
Led
Buzzer
Gearmotor - time-slicing

- esp32 (rtos + routing):
- connect to web app => user can only send motor direction/speed, output current ultrasonic data
- encryption?

Architecture

MCXC
Sync: while loop poll for uart data
Interrupt:
Hall R, L => mutex (reset of rotations per time period, send before reset)
Timing interrupt to calculate speeds
Send and receive to esp32 via uart
Line-tracking - preemptive
Ultrasonic, gy521 - polling

> MCXC Tasks:
Reading all the sensors => Queue: readers, writers -> not use global variables (This prevents different sensor tasks from fighting over the actuators.)
Packetising everything to send
Receiving all the motor data (producer consumer queue/mutex when the internet connection is slow - This is important because if the network becomes slow, you do not want the robot to execute several seconds of old commands. Each motor task should only receive the newest command.)
Left motor control
Right motor control
LED overall game timer

ESP1 works as the LAN router

> ESP1 Tasks
ESP2ReceiverTask
- Receives joystick commands from ESP2.
- Write the latest command to a left-wheel mailbox.
WebServerTask
- Receives the remote phone/laptop command.
- Write the latest command to a right-wheel mailbox.
- Sends the allowed ultrasonic data to the remote interface.
CommandMergeTask
- Read the latest left and right commands.
- Adds timestamps and sequence numbers.
- Sends a combined motor packet to the UART transmit queue.
MCXCUartTask
- Exchange framed UART packets with the MCXC444.
TelemetryRouterTask
- Routes permitted sensor data to the correct player.
- Enforces the asymmetric-information rules.
CloudTask
- Logs game results and calls the LLM between rounds.
- Must not delay motor-command routing.
ConnectionWatchdogTask
- Detects stale ESP2 or web-client commands.
- Sends a zero-speed command if either player disconnects.

ESP2(joystick) and laptop continuously send data
(only joystick, no other sensor/actuator on any esp)
Interrupts for joystick actions
> queue for the joystick data control
