#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

// Read both axes, but use the vertical axis to request one wheel's speed.
// The button stops that wheel while held. Motor/UART output is not here yet.
struct JoystickState {
  int x;
  int y;
  bool pressed;
  int rightPercent;
};

static QueueHandle_t joystickMailbox = nullptr;

static int joystickRightPercent(int y, bool pressed) {
  if (pressed) return 0;
  const int center = 2048;
  const int deadZone = 350;
  int offset = center - y;  // Pushing forward (lower VRy) is positive.
  if (offset > -deadZone && offset < deadZone) return 0;
  if (offset > 0) {
    int speed = (offset - deadZone) * 100 / (center - deadZone);
    return speed > 100 ? 100 : speed;
  }
  int speed = (-offset - deadZone) * 100 / (4095 - center - deadZone);
  return speed > 100 ? -100 : -speed;
}

static void joystickTask(void *unused) {
  (void)unused;
  TickType_t last = xTaskGetTickCount();
  for (;;) {
    JoystickState reading;
    reading.x = analogRead(JOYSTICK_X_PIN);
    reading.y = analogRead(JOYSTICK_Y_PIN);
    reading.pressed = digitalRead(JOYSTICK_SW_PIN) == LOW;
    reading.rightPercent = joystickRightPercent(reading.y, reading.pressed);
    xQueueOverwrite(joystickMailbox, &reading);  // Keep only the newest input.
    vTaskDelayUntil(&last, pdMS_TO_TICKS(20));
  }
}

static bool beginJoystick() {
  pinMode(JOYSTICK_X_PIN, INPUT);
  pinMode(JOYSTICK_Y_PIN, INPUT);
  pinMode(JOYSTICK_SW_PIN, INPUT_PULLUP);
  analogReadResolution(12);
  joystickMailbox = xQueueCreate(1, sizeof(JoystickState));
  if (joystickMailbox == nullptr) return false;
  return xTaskCreate(joystickTask, "joystick", 3072, nullptr, 2, nullptr) == pdPASS;
}

static JoystickState currentJoystick() {
  JoystickState reading = {2048, 2048, false, 0};
  if (joystickMailbox != nullptr) xQueuePeek(joystickMailbox, &reading, 0);
  return reading;
}
