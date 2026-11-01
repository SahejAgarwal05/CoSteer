/* MCXC444 sensor and actuator bring-up.
 * Wiring assumes 3.3 V logic. Divide a 5 V ultrasonic ECHO to 3.3 V.
 * Use external 3.3 V pull-ups for MPU6050 SDA/SCL. Power motors separately.
 * Motors need a driver with two direction inputs and one PWM enable per wheel.
 * Tie a driver STBY pin high if present. Use an active buzzer via a transistor.
 * Check the actual modules and wiring before flashing. MPU6050 AD0 is LOW.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "board.h"
#include "clock_config.h"
#include "fsl_debug_console.h"
#include "peripherals.h"
#include "pin_mux.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"

/* PTB0/1: I2C SCL/SDA (J4-2/4). PTC4/0: ultrasonic TRIG/ECHO
 * (J1-7/5). PTC5: line (J1-15). PTC6/7: Hall L/R (J1-9/11).
 * PTA12/13: PWM L/R (J1-8/J2-2). PTE20/21: left direction
 * (J4-1/3). PTD2/3: right direction (J2-4/J1-6).
 * PTE30: buzzer (J1-16). PTA4: board SW3.
 * UART2 TX PTE22 (J4-5) -> ESP32_1 RX GPIO21.
 * UART2 RX PTE23 (J4-7) <- ESP32_1 TX GPIO17. Common ground, 3.3 V.
 */
#define MPU_SCL 0U
#define MPU_SDA 1U
#define TRIG 4U
#define ECHO 0U
#define LINE 5U
#define HALL_L 6U
#define HALL_R 7U
#define PWM_L 12U
#define PWM_R 13U
#define DIR_L1 20U
#define DIR_L2 21U
#define DIR_R1 2U
#define DIR_R2 3U
#define BUZZER 30U
#define BUTTON 4U
#define RED 31U
#define GREEN 5U
#define BLUE 29U
#define PULSES_PER_REV 20U /* Replace after measuring the wheel encoder. */
#define OBSTACLE_CM 15U
#define GAME_MS 300000U
#define SAMPLE_MS 100U
#define TEST_DUTY 20
#define UART_BAUD 115200U
#define UART_TX 22U
#define UART_RX 23U
#define COMMAND_TIMEOUT_MS 250U
#define UART_LINE_SIZE 48U
#define UART_TX_SIZE 128U

typedef struct { char text[UART_LINE_SIZE]; } CommandLine;

typedef struct {
    uint16_t distanceCm, leftRpm, rightRpm;
    int16_t accelX, accelY, accelZ, gyroZ;
    bool lineFound, distanceOk, mpuOk, sensorOk, gameEnded, gameStarted;
    TickType_t startedAt;
} SensorState;
typedef enum { EVENT_COLLISION, EVENT_FINISH, EVENT_FAULT } Event;

static QueueHandle_t eventQueue;
static QueueHandle_t commandQueue;
static SemaphoreHandle_t stateMutex;
static SensorState state;
static volatile uint32_t leftPulses, rightPulses;
static char uartRxLine[UART_LINE_SIZE];
static uint8_t uartRxLength;
static bool uartRxOverflow;
static char uartTxLine[UART_TX_SIZE];
static volatile uint8_t uartTxLength, uartTxPosition;

static void output(PORT_Type *port, GPIO_Type *gpio, uint32_t pin)
{
    port->PCR[pin] = PORT_PCR_MUX(1);
    gpio->PCOR = 1UL << pin;
    gpio->PDDR |= 1UL << pin;
}

static void input(PORT_Type *port, GPIO_Type *gpio, uint32_t pin)
{
    port->PCR[pin] = PORT_PCR_MUX(1) | PORT_PCR_PE_MASK | PORT_PCR_PS_MASK;
    gpio->PDDR &= ~(1UL << pin);
}

static void delayUs(uint16_t us)
{
    uint16_t start = (uint16_t)TPM2->CNT;
    while ((uint16_t)((uint16_t)TPM2->CNT - start) < us) { }
}

static void timersInit(void)
{
    /* Internal 8 MHz source. TPM2 /8 counts microseconds; TPM1 makes 10 kHz PWM. */
    MCG->C1 |= MCG_C1_IRCLKEN_MASK;
    MCG->C2 |= MCG_C2_IRCS_MASK;
    MCG->SC &= ~MCG_SC_FCRDIV_MASK;
    MCG->MC &= ~MCG_MC_LIRC_DIV2_MASK;
    SIM->SOPT2 = (SIM->SOPT2 & ~SIM_SOPT2_TPMSRC_MASK) | SIM_SOPT2_TPMSRC(3);
    SIM->SCGC6 |= SIM_SCGC6_TPM1_MASK | SIM_SCGC6_TPM2_MASK;
    TPM2->SC = 0;
    TPM2->MOD = 0xFFFFU;
    TPM2->CNT = 0;
    TPM2->SC = TPM_SC_PS(3) | TPM_SC_CMOD(1);
    PORTA->PCR[PWM_L] = PORT_PCR_MUX(3);
    PORTA->PCR[PWM_R] = PORT_PCR_MUX(3);
    TPM1->SC = 0;
    TPM1->MOD = 799U;
    TPM1->CNT = 0;
    TPM1->CONTROLS[0].CnSC = TPM_CnSC_MSB_MASK | TPM_CnSC_ELSB_MASK;
    TPM1->CONTROLS[1].CnSC = TPM_CnSC_MSB_MASK | TPM_CnSC_ELSB_MASK;
    TPM1->CONTROLS[0].CnV = 0;
    TPM1->CONTROLS[1].CnV = 0;
    TPM1->SC = TPM_SC_CMOD(1);
}

static void wheel(bool left, int percent)
{
    GPIO_Type *port = left ? GPIOE : GPIOD;
    uint32_t a = left ? DIR_L1 : DIR_R1;
    uint32_t b = left ? DIR_L2 : DIR_R2;
    if (percent > 100) percent = 100;
    if (percent < -100) percent = -100;
    port->PCOR = (1UL << a) | (1UL << b);
    if (percent > 0) port->PSOR = 1UL << a;
    if (percent < 0) port->PSOR = 1UL << b;
    TPM1->CONTROLS[left ? 0 : 1].CnV =
        (uint32_t)(percent < 0 ? -percent : percent) * (TPM1->MOD + 1U) / 100U;
}

static void stopMotors(void)
{
    wheel(true, 0);
    wheel(false, 0);
}

static void led(bool red, bool green)
{
    /* Board RGB LED is active low. Red + green appears yellow. */
    GPIOE->PSOR = (1UL << RED) | (1UL << BLUE);
    GPIOD->PSOR = 1UL << GREEN;
    if (red) GPIOE->PCOR = 1UL << RED;
    if (green) GPIOD->PCOR = 1UL << GREEN;
}

static void buzzer(bool on)
{
    if (on) GPIOE->PSOR = 1UL << BUZZER;
    else GPIOE->PCOR = 1UL << BUZZER;
}

/* Simple open-drain software I2C for the MPU6050 at address 0x68. */
static void i2cLow(uint32_t pin)
{
    GPIOB->PCOR = 1UL << pin;
    GPIOB->PDDR |= 1UL << pin;
}
static void i2cRelease(uint32_t pin) { GPIOB->PDDR &= ~(1UL << pin); }
static bool sclHigh(void)
{
    uint16_t start;
    i2cRelease(MPU_SCL);
    start = (uint16_t)TPM2->CNT;
    while (!(GPIOB->PDIR & (1UL << MPU_SCL)))
        if ((uint16_t)((uint16_t)TPM2->CNT - start) > 100U) return false;
    delayUs(5);
    return true;
}
static bool i2cStart(void)
{
    i2cRelease(MPU_SDA);
    if (!sclHigh()) return false;
    i2cLow(MPU_SDA);
    delayUs(5);
    i2cLow(MPU_SCL);
    return true;
}
static void i2cStop(void)
{
    i2cLow(MPU_SDA);
    delayUs(5);
    (void)sclHigh();
    i2cRelease(MPU_SDA);
    delayUs(5);
}
static bool i2cWrite(uint8_t data)
{
    for (int bit = 7; bit >= 0; bit--) {
        if (data & (1U << bit)) i2cRelease(MPU_SDA);
        else i2cLow(MPU_SDA);
        delayUs(5);
        if (!sclHigh()) return false;
        i2cLow(MPU_SCL);
    }
    i2cRelease(MPU_SDA);
    delayUs(5);
    if (!sclHigh()) return false;
    bool ack = !(GPIOB->PDIR & (1UL << MPU_SDA));
    i2cLow(MPU_SCL);
    return ack;
}
static bool i2cRead(uint8_t *data, bool last)
{
    uint8_t value = 0;
    i2cRelease(MPU_SDA);
    for (int bit = 0; bit < 8; bit++) {
        delayUs(5);
        if (!sclHigh()) return false;
        value = (uint8_t)((value << 1) | !!(GPIOB->PDIR & (1UL << MPU_SDA)));
        i2cLow(MPU_SCL);
    }
    if (last) i2cRelease(MPU_SDA);
    else i2cLow(MPU_SDA);
    delayUs(5);
    if (!sclHigh()) return false;
    i2cLow(MPU_SCL);
    i2cRelease(MPU_SDA);
    *data = value;
    return true;
}
static bool mpuWrite(uint8_t reg, uint8_t value)
{
    bool ok = i2cStart() && i2cWrite(0xD0) && i2cWrite(reg) && i2cWrite(value);
    i2cStop();
    return ok;
}
static bool mpuRead(uint8_t reg, uint8_t *data, uint8_t count)
{
    bool ok = i2cStart() && i2cWrite(0xD0) && i2cWrite(reg) &&
              i2cStart() && i2cWrite(0xD1);
    for (uint8_t i = 0; ok && i < count; i++) ok = i2cRead(&data[i], i == count - 1U);
    i2cStop();
    return ok;
}
static int16_t word(uint8_t high, uint8_t low)
{
    return (int16_t)(((uint16_t)high << 8) | low);
}
static bool readMpu(SensorState *sample)
{
    uint8_t b[14];
    if (!mpuRead(0x3B, b, sizeof(b))) return false;
    sample->accelX = word(b[0], b[1]);
    sample->accelY = word(b[2], b[3]);
    sample->accelZ = word(b[4], b[5]);
    sample->gyroZ = word(b[12], b[13]);
    return true;
}

static bool mpuInit(void)
{
    uint8_t who = 0;
    /* 0x68 MPU6050, 0x70 MPU6500, 0x71/0x73 MPU9250/9255, 0x72/0x98 clones. */
    bool ok = mpuRead(0x75, &who, 1) &&
              (who == 0x68 || who == 0x70 || who == 0x71 || who == 0x72 ||
               who == 0x73 || who == 0x98) &&
              mpuWrite(0x6B, 0);
    PRINTF("MPU who=0x%02x ready=%d\r\n", who, ok);
    return ok;
}

static bool distance(uint16_t *cm)
{
    uint16_t start, pulse;
    GPIOC->PCOR = 1UL << TRIG;
    delayUs(2);
    GPIOC->PSOR = 1UL << TRIG;
    delayUs(10);
    GPIOC->PCOR = 1UL << TRIG;
    start = (uint16_t)TPM2->CNT;
    while (!(GPIOC->PDIR & (1UL << ECHO)))
        if ((uint16_t)((uint16_t)TPM2->CNT - start) > 30000U) return false;
    start = (uint16_t)TPM2->CNT;
    while (GPIOC->PDIR & (1UL << ECHO))
        if ((uint16_t)((uint16_t)TPM2->CNT - start) > 30000U) return false;
    pulse = (uint16_t)((uint16_t)TPM2->CNT - start);
    *cm = pulse / 58U; /* HC-SR04-style pulse; verify against actual module. */
    return true;
}

void PORTC_PORTD_IRQHandler(void)
{
    uint32_t flags = PORTC->ISFR;
    if (flags & (1UL << HALL_L)) leftPulses++;
    if (flags & (1UL << HALL_R)) rightPulses++;
    PORTC->ISFR = flags & ((1UL << HALL_L) | (1UL << HALL_R));
}

/* UART2 follows the lab 3 interrupt example. The ISR only moves bytes. */
static void uartInit(void)
{
    uint32_t busClock, sbr;
    NVIC_DisableIRQ(UART2_FLEXIO_IRQn);
    SIM->SCGC4 |= SIM_SCGC4_UART2_MASK;
    PORTE->PCR[UART_TX] = PORT_PCR_MUX(4);
    PORTE->PCR[UART_RX] = PORT_PCR_MUX(4);
    UART2->C2 = 0;
    busClock = CLOCK_GetBusClkFreq();
    sbr = (busClock + UART_BAUD * 8U) / (UART_BAUD * 16U);
    UART2->BDH = (UART2->BDH & ~UART_BDH_SBR_MASK) |
                 ((sbr >> 8) & UART_BDH_SBR_MASK);
    UART2->BDL = (uint8_t)sbr;
    UART2->C1 &= ~(UART_C1_LOOPS_MASK | UART_C1_RSRC_MASK |
                   UART_C1_PE_MASK | UART_C1_M_MASK);
    UART2->C2 = UART_C2_TE_MASK | UART_C2_RE_MASK | UART_C2_RIE_MASK;
    NVIC_SetPriority(UART2_FLEXIO_IRQn, 3);
    NVIC_ClearPendingIRQ(UART2_FLEXIO_IRQn);
    NVIC_EnableIRQ(UART2_FLEXIO_IRQn);
}

void UART2_FLEXIO_IRQHandler(void)
{
    BaseType_t wake = pdFALSE;
    uint8_t status = UART2->S1;
    if (status & UART_S1_RDRF_MASK) {
        char c = (char)UART2->D;
        if (c == '\0' || (status & (UART_S1_OR_MASK | UART_S1_NF_MASK |
                                     UART_S1_FE_MASK | UART_S1_PF_MASK)))
            uartRxOverflow = true;
        if (c == '\n') {
            if (!uartRxOverflow && uartRxLength > 0U) {
                CommandLine line;
                memcpy(line.text, uartRxLine, uartRxLength);
                line.text[uartRxLength] = '\0';
                xQueueOverwriteFromISR(commandQueue, &line, &wake);
            }
            uartRxLength = 0;
            uartRxOverflow = false;
        } else if (c != '\r' && !uartRxOverflow) {
            if (uartRxLength < UART_LINE_SIZE - 1U)
                uartRxLine[uartRxLength++] = c;
            else uartRxOverflow = true;
        }
    }
    if ((status & UART_S1_TDRE_MASK) && (UART2->C2 & UART_C2_TIE_MASK)) {
        if (uartTxPosition < uartTxLength) UART2->D = uartTxLine[uartTxPosition++];
        else {
            UART2->C2 &= ~UART_C2_TIE_MASK;
            uartTxLength = 0;
        }
    }
    portYIELD_FROM_ISR(wake);
}

static bool uartSend(const char *text, size_t length)
{
    bool accepted = false;
    if (length == 0U || length > UART_TX_SIZE) return false;
    taskENTER_CRITICAL();
    if (uartTxLength == 0U) {
        memcpy(uartTxLine, text, length);
        uartTxPosition = 0;
        uartTxLength = (uint8_t)length;
        UART2->C2 |= UART_C2_TIE_MASK;
        accepted = true;
    }
    taskEXIT_CRITICAL();
    return accepted;
}

/* Command format: C,<left percent>,<right percent>\n. */
static bool parseCommand(const char *text, int *left, int *right)
{
    char *end;
    long l, r;
    if (text[0] != 'C' || text[1] != ',') return false;
    l = strtol(text + 2, &end, 10);
    if (end == text + 2 || *end != ',') return false;
    const char *start = end + 1;
    r = strtol(start, &end, 10);
    if (end == start || *end != '\0' || l < -100 || l > 100 ||
        r < -100 || r > 100) return false;
    *left = (int)l;
    *right = (int)r;
    return true;
}

static void hardwareInit(void)
{
    SIM->SCGC5 |= SIM_SCGC5_PORTA_MASK | SIM_SCGC5_PORTB_MASK |
                  SIM_SCGC5_PORTC_MASK | SIM_SCGC5_PORTD_MASK | SIM_SCGC5_PORTE_MASK;
    output(PORTC, GPIOC, TRIG);
    input(PORTC, GPIOC, ECHO);
    input(PORTC, GPIOC, LINE);
    input(PORTC, GPIOC, HALL_L);
    input(PORTC, GPIOC, HALL_R);
    input(PORTA, GPIOA, BUTTON);
    output(PORTE, GPIOE, DIR_L1);
    output(PORTE, GPIOE, DIR_L2);
    output(PORTD, GPIOD, DIR_R1);
    output(PORTD, GPIOD, DIR_R2);
    output(PORTE, GPIOE, BUZZER);
    output(PORTE, GPIOE, RED);
    output(PORTE, GPIOE, BLUE);
    output(PORTD, GPIOD, GREEN);
    led(false, false);
    buzzer(false);
    /* Internal pull-ups back up any module pull-ups. */
    PORTB->PCR[MPU_SCL] = PORT_PCR_MUX(1) | PORT_PCR_PE_MASK | PORT_PCR_PS_MASK;
    PORTB->PCR[MPU_SDA] = PORT_PCR_MUX(1) | PORT_PCR_PE_MASK | PORT_PCR_PS_MASK;
    i2cRelease(MPU_SCL);
    i2cRelease(MPU_SDA);
    timersInit();
    stopMotors();
    PORTC->PCR[HALL_L] |= PORT_PCR_IRQC(9); /* Rising edge. */
    PORTC->PCR[HALL_R] |= PORT_PCR_IRQC(9);
    PORTC->ISFR = (1UL << HALL_L) | (1UL << HALL_R);
    NVIC_SetPriority(PORTC_PORTD_IRQn, 3);
    NVIC_ClearPendingIRQ(PORTC_PORTD_IRQn);
    NVIC_EnableIRQ(PORTC_PORTD_IRQn);
}

static void sensorTask(void *arg)
{
    SensorState sample = {0};
    bool oldObstacle = false, oldFault = false, oldFinish = false;
    unsigned report = 0;
    TickType_t last = xTaskGetTickCount();
    bool mpuReady = false;
    (void)arg;
    for (;;) {
        uint32_t l, r;
        bool rangeOk = distance(&sample.distanceCm);
        /* Retry about once a second so the debug print does not flood. */
        if (!mpuReady && report == 0U) mpuReady = mpuInit();
        bool motionOk = mpuReady && readMpu(&sample);
        if (!motionOk) mpuReady = false;
        bool obstacle = rangeOk && sample.distanceCm <= OBSTACLE_CM;
        sample.lineFound = !(GPIOC->PDIR & (1UL << LINE)); /* Active low. */
        sample.distanceOk = rangeOk;
        sample.mpuOk = motionOk;
        sample.sensorOk = rangeOk && motionOk;
        taskENTER_CRITICAL();
        l = leftPulses; r = rightPulses;
        leftPulses = 0; rightPulses = 0;
        taskEXIT_CRITICAL();
        sample.leftRpm = (uint16_t)(l * 600U / PULSES_PER_REV);
        sample.rightRpm = (uint16_t)(r * 600U / PULSES_PER_REV);
        if (xSemaphoreTake(stateMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
            sample.gameEnded = state.gameEnded ||
                               (state.gameStarted && sample.lineFound);
            sample.gameStarted = state.gameStarted;
            sample.startedAt = state.startedAt;
            state = sample;
            xSemaphoreGive(stateMutex);
        }
        bool finishNow = sample.gameStarted && sample.lineFound;
        if (finishNow && !oldFinish) {
            Event e = EVENT_FINISH;
            xQueueSend(eventQueue, &e, 0);
        } else if (obstacle && !oldObstacle) {
            Event e = EVENT_COLLISION;
            xQueueSend(eventQueue, &e, 0);
        }
        if (!sample.sensorOk && !oldFault) {
            Event e = EVENT_FAULT;
            xQueueSend(eventQueue, &e, 0);
        }
        oldObstacle = obstacle;
        oldFault = !sample.sensorOk;
        oldFinish = finishNow;
        if (++report == 10U) {
            report = 0;
            /* PRINTF shows negative %d as unsigned and lacks %f, so print
             * the sign by hand. 131 counts per deg/s at the default range. */
            uint32_t tenths = ((uint32_t)abs(sample.gyroZ) * 10U + 65U) / 131U;
            bool saturated = sample.gyroZ >= 32767 || sample.gyroZ <= -32767;
            PRINTF("sensor ok=%d range=%d mpu=%d distance=%d cm line=%d "
                   "Hall RPM L=%d R=%d gyroZ=%s%u.%u deg/s%s\r\n",
                   sample.sensorOk, rangeOk, motionOk, sample.distanceCm,
                   sample.lineFound, sample.leftRpm, sample.rightRpm,
                   sample.gyroZ < 0 && tenths > 0U ? "-" : "", tenths / 10U, tenths % 10U,
                   saturated ? " (max)" : "");
        }
        vTaskDelayUntil(&last, pdMS_TO_TICKS(SAMPLE_MS));
    }
}

static void motorTask(void *arg)
{
    bool uartSeen = false;
    TickType_t commandAt = 0;
    int leftCommand = 0, rightCommand = 0;
    (void)arg;
    for (;;) {
        CommandLine line;
        SensorState current;
        bool pressed = !(GPIOA->PDIR & (1UL << BUTTON));
        bool valid = false;
        bool fresh;
        if (xQueueReceive(commandQueue, &line, 0) == pdTRUE &&
            parseCommand(line.text, &leftCommand, &rightCommand)) {
            uartSeen = true;
            commandAt = xTaskGetTickCount();
        }
        fresh = uartSeen && xTaskGetTickCount() - commandAt <
                             pdMS_TO_TICKS(COMMAND_TIMEOUT_MS);
        if (xSemaphoreTake(stateMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
            if (((fresh && (leftCommand != 0 || rightCommand != 0)) ||
                 (!uartSeen && pressed)) && state.sensorOk &&
                !state.gameEnded && !state.gameStarted) {
                state.gameStarted = true;
                state.startedAt = xTaskGetTickCount();
            }
            if (state.gameStarted &&
                xTaskGetTickCount() - state.startedAt >= pdMS_TO_TICKS(GAME_MS))
                state.gameEnded = true;
            current = state;
            valid = true;
            xSemaphoreGive(stateMutex);
        }
        /* SW3 remains a bench test until the first valid UART command arrives. */
        if (valid && current.gameStarted && !current.gameEnded &&
            current.sensorOk && current.distanceCm > OBSTACLE_CM) {
            if (fresh) {
                wheel(true, leftCommand);
                wheel(false, rightCommand);
            } else if (!uartSeen && pressed) {
                wheel(true, TEST_DUTY);
                wheel(false, TEST_DUTY);
            } else stopMotors();
        } else stopMotors();
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void feedbackTask(void *arg)
{
    TickType_t buzzerUntil = 0;
    (void)arg;
    for (;;) {
        Event e;
        SensorState current;
        TickType_t now;
        if (xQueueReceive(eventQueue, &e, pdMS_TO_TICKS(50)) == pdTRUE) {
            now = xTaskGetTickCount();
            if (e == EVENT_COLLISION) buzzerUntil = now + pdMS_TO_TICKS(150);
            if (e == EVENT_FINISH) buzzerUntil = now + pdMS_TO_TICKS(500);
            if (e == EVENT_FAULT) buzzerUntil = now + pdMS_TO_TICKS(300);
        }
        now = xTaskGetTickCount();
        buzzer((int32_t)(buzzerUntil - now) > 0);
        if (xSemaphoreTake(stateMutex, pdMS_TO_TICKS(10)) != pdTRUE) continue;
        current = state;
        xSemaphoreGive(stateMutex);
        if (current.gameEnded || !current.sensorOk)
            led(((now / pdMS_TO_TICKS(100)) & 1U) == 0U, false);
        else if (!current.gameStarted ||
                 now - current.startedAt < pdMS_TO_TICKS(GAME_MS / 2U))
            led(false, true);
        else {
            bool on = ((now / pdMS_TO_TICKS(500)) & 1U) == 0U;
            led(on, on);
        }
    }
}

static void telemetryTask(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    (void)arg;
    for (;;) {
        SensorState current;
        char line[UART_TX_SIZE];
        char distanceField[12];
        char gyroField[12];
        if (xSemaphoreTake(stateMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
            current = state;
            xSemaphoreGive(stateMutex);
            if (current.distanceOk)
                snprintf(distanceField, sizeof(distanceField), "%u",
                         (unsigned)current.distanceCm);
            else strcpy(distanceField, "null");
            if (current.mpuOk) {
                /* deg/s to one decimal without floats; 131 counts per deg/s. */
                unsigned tenths = ((unsigned)abs(current.gyroZ) * 10U + 65U) / 131U;
                snprintf(gyroField, sizeof(gyroField), "%s%u.%u",
                         current.gyroZ < 0 && tenths > 0U ? "-" : "",
                         tenths / 10U, tenths % 10U);
            } else strcpy(gyroField, "null");
            int n = snprintf(line, sizeof(line),
                             "{\"distance_cm\":%s,\"left_rpm\":%u,"
                             "\"right_rpm\":%u,\"gyro_z_dps\":%s,"
                             "\"game_ended\":%s}\n",
                             distanceField, (unsigned)current.leftRpm,
                             (unsigned)current.rightRpm, gyroField,
                             current.gameEnded ? "true" : "false");
            if (n > 0 && n < (int)sizeof(line)) uartSend(line, (size_t)n);
        }
        vTaskDelayUntil(&last, pdMS_TO_TICKS(SAMPLE_MS));
    }
}

int main(void)
{
    BOARD_InitBootPins();
    BOARD_InitBootClocks();
    BOARD_InitBootPeripherals();
#ifndef BOARD_INIT_DEBUG_CONSOLE_PERIPHERAL
    BOARD_InitDebugConsole();
#endif
    hardwareInit();
    eventQueue = xQueueCreate(8, sizeof(Event));
    commandQueue = xQueueCreate(1, sizeof(CommandLine));
    stateMutex = xSemaphoreCreateMutex();
    if (eventQueue == NULL || commandQueue == NULL || stateMutex == NULL ||
        xTaskCreate(sensorTask, "sensors", configMINIMAL_STACK_SIZE + 200,
                    NULL, 1, NULL) != pdPASS ||
        xTaskCreate(motorTask, "motors", configMINIMAL_STACK_SIZE + 100,
                    NULL, 2, NULL) != pdPASS ||
        xTaskCreate(feedbackTask, "feedback", configMINIMAL_STACK_SIZE + 100,
                    NULL, 2, NULL) != pdPASS ||
        xTaskCreate(telemetryTask, "uart_tx", configMINIMAL_STACK_SIZE + 200,
                    NULL, 1, NULL) != pdPASS) {
        stopMotors(); led(true, false);
        for (;;) { }
    }
    uartInit();
    vTaskStartScheduler();
    stopMotors();
    for (;;) { }
}
