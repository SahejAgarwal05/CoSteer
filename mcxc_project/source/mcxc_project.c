/* MCXC444 sensor and actuator bring-up.
 * Wiring assumes 3.3 V logic. Divide a 5 V ultrasonic ECHO to 3.3 V.
 * Use external 3.3 V pull-ups for MPU6050 SDA/SCL. Power motors separately.
 * Motors need a driver with two direction inputs per wheel. With enable pins
 * tied to 5 V, leave the MCXC PWM outputs disconnected from those pins.
 * Tie a driver STBY pin high if present. Use an active buzzer via a transistor.
 * Check the actual modules and wiring before flashing. MPU6050 AD0 is LOW.
 */
#include <stdbool.h>
#include <stdint.h>
#include <math.h>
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
 * (J1-7/5). PTC6/7: Hall L/R (J1-9/11).
 * PTA12/13: PWM L/R (J1-8/J2-2; unused if enable is tied high).
 * PTD6/7: left direction (J2-8/J2-10). PTD2/3: right direction
 * (J2-4/J1-6).
 * PTE30: buzzer (J1-16). PTA4: board SW3.
 * PTE24/25: onboard FXLS8974CF accelerometer I2C SCL/SDA (address 0x18).
 * UART2 TX PTE22 (J4-5) -> ESP32_1 RX GPIO21.
 * UART2 RX PTE23 (J4-7) <- ESP32_1 TX GPIO17. Common ground, 3.3 V.
 */
#define MPU_SCL 0U
#define MPU_SDA 1U
#define ACC_SCL 24U
#define ACC_SDA 25U
#define TRIG 4U
#define ECHO 0U
#define HALL_L 6U
#define HALL_R 7U
#define PWM_L 12U
#define PWM_R 13U
#define DIR_L1 6U
#define DIR_L2 7U
#define DIR_R1 2U
#define DIR_R2 3U
#define BUZZER 30U
#define BUTTON 4U
#define RED 31U
#define GREEN 5U
#define BLUE 29U
#define PULSES_PER_REV 5U /* Five magnets per wheel, one rising edge each. */
#define WHEEL_DIAMETER_CM 6.5f /* Replace after driving a measured 1 m. */
#define CM_PER_PULSE (3.14159265f * WHEEL_DIAMETER_CM / PULSES_PER_REV)
#define ODOM_MS 10U
#define GYRO_LSB_PER_DPS 65.5f /* +-500 deg/s range. */
#define GYRO_DEADBAND_DPS 0.3f
#define BIAS_SAMPLES 200U /* 2 s of stillness at 100 Hz. */
#define STILL_MS 500U /* Motors off this long before the car counts as still. */
/* Collision detection. Tune the g thresholds from the logged peaks. */
#define ACC_COUNTS_PER_G 1024.0f /* FXLS8974 default +-2 g range. */
/* Jolts use the horizontal plane (board x and y), so a hit from any side
 * counts and the board's mounting direction does not matter. This assumes
 * the board lies flat, with z vertical. */
#define IMPACT_G 0.6f /* Jolt that needs the wheels to confirm it. */
#define HARD_IMPACT_G 1.2f /* Jolt large enough to count on its own. */
#define IMPACT_SAMPLES 2U /* Consecutive samples over the threshold. */
#define BLANK_MS 300U /* Ignore impacts and stalls after a command change. */
#define CONFIRM_MS 500U /* After a jolt, wait this long for a wheel to slow. */
#define LATE_FACTOR 1.5f /* A pulse this late (vs the last interval) means slowing. */
#define STALL_INTERVALS 4.0f
#define STALL_MS 300U /* A commanded wheel with no pulse this long is stalled. */
#define REARM_MS 1000U /* Also the shortest time "collided" stays set. */
#define RECOVER_PULSES 2U /* Pulses on a driven wheel needed to clear a collision. */
/* Recovery also needs the car itself to move, not just slipping wheels. */
#define RECOVER_TURN_DPS 5.0f /* Sustained turn rate that shows real motion. */
#define RECOVER_TURN_SAMPLES 3U
#define RECOVER_JOLT_G 0.3f /* Jolt from starting or stopping that shows real motion. */
#define GAME_MS 300000U
#define SAMPLE_MS 100U
#define TEST_DUTY 20
#define DEBUG_PRINTS 1 /* 1 enables the debug console prints. */
#define UART_BAUD 115200U
#define UART_TX 22U
#define UART_RX 23U
#define COMMAND_TIMEOUT_MS 250U
#define MOTOR_COMMAND_FLAG 0x80U
#define UART_TX_SIZE 200U

typedef struct { int8_t left, right; } MotorCommand;

/* Pose: bearing is -180..180 deg from the starting direction, positive
 * clockwise. x is forward of
 * the start point and y is to its right. */
typedef struct {
    uint16_t distanceCm;
    float bearingDeg, xCm, yCm;
    float joltPeakG; /* Largest horizontal jolt since the last debug print. */
    bool collided; /* Set by a collision, cleared once the car is moving again. */
    uint32_t collisionCount; /* Since reset. */
    bool distanceOk, mpuOk, poseOk, sensorOk, gameEnded, gameStarted;
    TickType_t startedAt;
} SensorState;
typedef enum { EVENT_COLLISION, EVENT_FINISH, EVENT_FAULT } Event;

static QueueHandle_t eventQueue;
static QueueHandle_t commandQueue;
static SemaphoreHandle_t stateMutex;
static SensorState state;
static volatile uint32_t leftPulses, rightPulses;
/* Per wheel (0 left, 1 right): current output sign, and the last nonzero
 * sign so pulses while coasting keep their direction. */
static volatile int8_t wheelOut[2], wheelDir[2] = {1, 1};
static volatile TickType_t wheelSince[2]; /* When each wheel's output last changed. */
/* Latest bias-corrected yaw rate from odometryTask, for collision recovery. */
static volatile float gyroRateDps;
static volatile bool gyroValid;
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
    GPIO_Type *port = GPIOD;
    uint32_t a = left ? DIR_L1 : DIR_R1;
    uint32_t b = left ? DIR_L2 : DIR_R2;
    if (percent > 100) percent = 100;
    if (percent < -100) percent = -100;
    port->PCOR = (1UL << a) | (1UL << b);
    if (percent > 0) port->PSOR = 1UL << a;
    if (percent < 0) port->PSOR = 1UL << b;
    int8_t out = (int8_t)(percent > 0 ? 1 : percent < 0 ? -1 : 0);
    if (out != wheelOut[left ? 0 : 1]) wheelSince[left ? 0 : 1] = xTaskGetTickCount();
    wheelOut[left ? 0 : 1] = out;
    if (out != 0) wheelDir[left ? 0 : 1] = out;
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

/* Simple open-drain software I2C. Two devices on separate pins: the MPU
 * on PTB0/1 and the onboard accelerometer on PTE24/25. Only odometryTask
 * uses it, so the current-device pointer needs no locking. */
typedef struct { GPIO_Type *gpio; uint32_t scl, sda; uint8_t addr; } I2cDevice;
static const I2cDevice mpuDev = {GPIOB, MPU_SCL, MPU_SDA, 0x68};
static const I2cDevice accDev = {GPIOE, ACC_SCL, ACC_SDA, 0x18};
static const I2cDevice *i2c = &mpuDev;

static void i2cLow(uint32_t pin)
{
    i2c->gpio->PCOR = 1UL << pin;
    i2c->gpio->PDDR |= 1UL << pin;
}
static void i2cRelease(uint32_t pin) { i2c->gpio->PDDR &= ~(1UL << pin); }
static bool sclHigh(void)
{
    uint16_t start;
    i2cRelease(i2c->scl);
    start = (uint16_t)TPM2->CNT;
    while (!(i2c->gpio->PDIR & (1UL << i2c->scl)))
        if ((uint16_t)((uint16_t)TPM2->CNT - start) > 100U) return false;
    delayUs(5);
    return true;
}
static bool i2cStart(void)
{
    i2cRelease(i2c->sda);
    if (!sclHigh()) return false;
    i2cLow(i2c->sda);
    delayUs(5);
    i2cLow(i2c->scl);
    return true;
}
static void i2cStop(void)
{
    i2cLow(i2c->sda);
    delayUs(5);
    (void)sclHigh();
    i2cRelease(i2c->sda);
    delayUs(5);
}
static bool i2cWrite(uint8_t data)
{
    for (int bit = 7; bit >= 0; bit--) {
        if (data & (1U << bit)) i2cRelease(i2c->sda);
        else i2cLow(i2c->sda);
        delayUs(5);
        if (!sclHigh()) return false;
        i2cLow(i2c->scl);
    }
    i2cRelease(i2c->sda);
    delayUs(5);
    if (!sclHigh()) return false;
    bool ack = !(i2c->gpio->PDIR & (1UL << i2c->sda));
    i2cLow(i2c->scl);
    return ack;
}
static bool i2cRead(uint8_t *data, bool last)
{
    uint8_t value = 0;
    i2cRelease(i2c->sda);
    for (int bit = 0; bit < 8; bit++) {
        delayUs(5);
        if (!sclHigh()) return false;
        value = (uint8_t)((value << 1) | !!(i2c->gpio->PDIR & (1UL << i2c->sda)));
        i2cLow(i2c->scl);
    }
    if (last) i2cRelease(i2c->sda);
    else i2cLow(i2c->sda);
    delayUs(5);
    if (!sclHigh()) return false;
    i2cLow(i2c->scl);
    i2cRelease(i2c->sda);
    *data = value;
    return true;
}
static bool regWrite(const I2cDevice *dev, uint8_t reg, uint8_t value)
{
    i2c = dev;
    bool ok = i2cStart() && i2cWrite((uint8_t)(dev->addr << 1)) && i2cWrite(reg) &&
              i2cWrite(value);
    i2cStop();
    return ok;
}
static bool regRead(const I2cDevice *dev, uint8_t reg, uint8_t *data, uint8_t count)
{
    i2c = dev;
    bool ok = i2cStart() && i2cWrite((uint8_t)(dev->addr << 1)) && i2cWrite(reg) &&
              i2cStart() && i2cWrite((uint8_t)((dev->addr << 1) | 1U));
    for (uint8_t i = 0; ok && i < count; i++) ok = i2cRead(&data[i], i == count - 1U);
    i2cStop();
    return ok;
}
static int16_t word(uint8_t high, uint8_t low)
{
    return (int16_t)(((uint16_t)high << 8) | low);
}
static bool readGyroZ(int16_t *raw)
{
    uint8_t b[2];
    if (!regRead(&mpuDev, 0x47, b, sizeof(b))) return false;
    *raw = word(b[0], b[1]);
    return true;
}

/* A reset mid-read can leave the MPU holding SDA low. Clock SCL until it
 * lets go, then send a stop. */
static void i2cRecover(void)
{
    i2cRelease(i2c->sda);
    for (int i = 0; i < 9 && !(i2c->gpio->PDIR & (1UL << i2c->sda)); i++) {
        i2cLow(i2c->scl);
        delayUs(5);
        (void)sclHigh();
    }
    i2cStop();
}

static bool mpuInit(void)
{
    uint8_t who = 0;
    bool scl, sda;
    i2c = &mpuDev;
    i2cRelease(i2c->scl);
    i2cRelease(i2c->sda);
    delayUs(5);
    /* Idle bus should read scl=1 sda=1. */
    scl = (i2c->gpio->PDIR & (1UL << i2c->scl)) != 0U;
    sda = (i2c->gpio->PDIR & (1UL << i2c->sda)) != 0U;
    if (scl && !sda) i2cRecover();
    /* 0x68 MPU6050, 0x70 MPU6500, 0x71/0x73 MPU9250/9255, 0x72/0x98 clones. */
    bool ok = regRead(&mpuDev, 0x75, &who, 1) &&
              (who == 0x68 || who == 0x70 || who == 0x71 || who == 0x72 ||
               who == 0x73 || who == 0x98) &&
              regWrite(&mpuDev, 0x6B, 0) &&
              regWrite(&mpuDev, 0x19, 9) &&    /* 100 Hz sample rate. */
              regWrite(&mpuDev, 0x1A, 3) &&    /* ~42 Hz low-pass filter. */
              regWrite(&mpuDev, 0x1B, 0x08);   /* +-500 deg/s. */
#if DEBUG_PRINTS
    PRINTF("MPU idle scl=%d sda=%d who=0x%02x ready=%d\r\n", scl, sda, who, ok);
#endif
    return ok;
}

/* Onboard FXLS8974CF: 100 Hz, default +-2 g. Must be in standby to configure. */
static bool accInit(void)
{
    uint8_t who = 0;
    bool ok = regRead(&accDev, 0x13, &who, 1) && who == 0x86 &&
              regWrite(&accDev, 0x15, 0x00) &&  /* SENS_CONFIG1: standby, +-2 g. */
              regWrite(&accDev, 0x17, 0x50) &&  /* SENS_CONFIG3: 100 Hz. */
              regWrite(&accDev, 0x15, 0x01);    /* Active. */
#if DEBUG_PRINTS
    PRINTF("ACC who=0x%02x ready=%d\r\n", who, ok);
#endif
    return ok;
}

static bool readAccel(int16_t a[3])
{
    uint8_t b[6];
    if (!regRead(&accDev, 0x04, b, sizeof(b))) return false;
    for (int i = 0; i < 3; i++) a[i] = word(b[2 * i + 1], b[2 * i]); /* LSB first. */
    return true;
}

static bool distance(uint16_t *cm)
{
    uint16_t start, pulse = 0;
    bool ok = false;
    /* Stop the odometry task from stretching the echo timing. Interrupts
     * still run, and the timeouts cap the pause at about 60 ms. */
    vTaskSuspendAll();
    GPIOC->PCOR = 1UL << TRIG;
    delayUs(2);
    GPIOC->PSOR = 1UL << TRIG;
    delayUs(10);
    GPIOC->PCOR = 1UL << TRIG;
    start = (uint16_t)TPM2->CNT;
    while (!(GPIOC->PDIR & (1UL << ECHO)) &&
           (uint16_t)((uint16_t)TPM2->CNT - start) <= 30000U) { } /* TEST: was 5000U */
    if (GPIOC->PDIR & (1UL << ECHO)) {
        start = (uint16_t)TPM2->CNT;
        while ((GPIOC->PDIR & (1UL << ECHO)) &&
               (uint16_t)((uint16_t)TPM2->CNT - start) <= 30000U) { }
        if (!(GPIOC->PDIR & (1UL << ECHO))) {
            pulse = (uint16_t)((uint16_t)TPM2->CNT - start);
            ok = true;
        }
    }
    (void)xTaskResumeAll();
    if (ok) *cm = pulse / 58U; /* HC-SR04-style pulse; verify against actual module. */
    return ok;
}

/* Formats one decimal place without %f, which the printf here lacks. */
static void tenths(char *out, size_t size, float value)
{
    int32_t t = (int32_t)(value * 10.0f + (value < 0.0f ? -0.5f : 0.5f));
    uint32_t m = (uint32_t)(t < 0 ? -t : t);
    snprintf(out, size, "%s%lu.%lu", t < 0 ? "-" : "",
             (unsigned long)(m / 10U), (unsigned long)(m % 10U));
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
        uint8_t byte = UART2->D;
        if (!(status & (UART_S1_OR_MASK | UART_S1_NF_MASK |
                        UART_S1_FE_MASK | UART_S1_PF_MASK)) &&
            (byte & 0xF0U) == MOTOR_COMMAND_FLAG) {
            uint8_t left = (byte >> 2) & 3U;
            uint8_t right = byte & 3U;
            if (left <= 2U && right <= 2U) {
                MotorCommand command = {
                    left == 2U ? -1 : (int8_t)left,
                    right == 2U ? -1 : (int8_t)right
                };
                xQueueOverwriteFromISR(commandQueue, &command, &wake);
            }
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

static void hardwareInit(void)
{
    SIM->SCGC5 |= SIM_SCGC5_PORTA_MASK | SIM_SCGC5_PORTB_MASK |
                  SIM_SCGC5_PORTC_MASK | SIM_SCGC5_PORTD_MASK | SIM_SCGC5_PORTE_MASK;
    output(PORTC, GPIOC, TRIG);
    input(PORTC, GPIOC, ECHO);
    input(PORTC, GPIOC, HALL_L);
    input(PORTC, GPIOC, HALL_R);
    input(PORTA, GPIOA, BUTTON);
    output(PORTD, GPIOD, DIR_L1);
    output(PORTD, GPIOD, DIR_L2);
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
    PORTE->PCR[ACC_SCL] = PORT_PCR_MUX(1) | PORT_PCR_PE_MASK | PORT_PCR_PS_MASK;
    PORTE->PCR[ACC_SDA] = PORT_PCR_MUX(1) | PORT_PCR_PE_MASK | PORT_PCR_PS_MASK;
    GPIOB->PDDR &= ~((1UL << MPU_SCL) | (1UL << MPU_SDA));
    GPIOE->PDDR &= ~((1UL << ACC_SCL) | (1UL << ACC_SDA));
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
    bool oldFault = false;
    unsigned report = 0;
    TickType_t last = xTaskGetTickCount();
    (void)arg;
    for (;;) {
        uint16_t cm = 0;
        bool rangeOk = distance(&cm);
        /* Update only this task's fields; odometryTask owns the pose. */
        if (xSemaphoreTake(stateMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
            if (rangeOk) state.distanceCm = cm;
            state.distanceOk = rangeOk;
            state.sensorOk = rangeOk && state.mpuOk;
            sample = state;
            if (report == 9U) state.joltPeakG = 0.0f; /* Printed below. */
            xSemaphoreGive(stateMutex);
        }
        if (!sample.sensorOk && !oldFault) {
            Event e = EVENT_FAULT;
            xQueueSend(eventQueue, &e, 0);
        }
        oldFault = !sample.sensorOk;
        if (++report == 10U) {
            report = 0;
#if DEBUG_PRINTS
            char b[12], x[12], y[12], j[12];
            tenths(b, sizeof(b), sample.bearingDeg);
            tenths(x, sizeof(x), sample.xCm);
            tenths(y, sizeof(y), sample.yCm);
            /* Peak jolt over the last second, in tenths of a g. */
            tenths(j, sizeof(j), sample.joltPeakG * 10.0f);
            PRINTF("sensor ok=%d range=%d mpu=%d pose=%d distance=%d cm "
                   "bearing=%s deg x=%s cm y=%s cm jolt peak=%s (0.1 g)\r\n",
                   sample.sensorOk, rangeOk, sample.mpuOk, sample.poseOk,
                   sample.distanceCm, b, x, y, j);
#endif
        }
        vTaskDelayUntil(&last, pdMS_TO_TICKS(SAMPLE_MS));
    }
}

static void publishPose(bool mpuOk, bool poseOk, float heading, float x, float y)
{
    /* Wrap to [-180, 180); positive is clockwise. */
    float bearing = fmodf(180.0f - heading, 360.0f);
    if (bearing < 0.0f) bearing += 360.0f;
    bearing -= 180.0f;
    if (xSemaphoreTake(stateMutex, pdMS_TO_TICKS(5)) == pdTRUE) {
        state.mpuOk = mpuOk;
        state.poseOk = poseOk;
        state.bearingDeg = bearing;
        state.xCm = x;
        state.yCm = -y;
        xSemaphoreGive(stateMutex);
    }
}

/* Collision detection, called every odometry tick. While a wheel is
 * commanded on, past the spin-up blank, a collision is any of:
 *  - a jolt over IMPACT_G, then a commanded wheel's next pulse arriving late
 *    within CONFIRM_MS (the wheels confirm the car was actually stopped),
 *  - a jolt over HARD_IMPACT_G on its own,
 *  - a commanded wheel getting no Hall pulses for long enough (a slow push).
 * With 5 magnets a wheel pulses only every ~100 ms, so a slowdown shows up as
 * a late pulse after the jolt rather than a drop in a short pulse count. */
static void collisionStep(TickType_t now, const uint32_t pulses[2], bool settled)
{
    static bool accReady, latched[2], pending, fired, collided, motionSeen;
    static unsigned turnCount, moveJoltCount;
    static uint32_t collisionCount, sinceCollision[2];
    static unsigned retry, failures, accCount, overCount, hardCount;
    static float accSum[2], baseline[2];
    static TickType_t lastPulseAt[2], interval[2], seenSince[2], pulseCount[2];
    static TickType_t impactAt, collisionAt;
    const TickType_t blank = pdMS_TO_TICKS(BLANK_MS);
    float jolt = 0.0f; /* Horizontal, high-passed, in g. */
    bool anyMoving = false, lateNow = false, stallNow = false;
    int16_t a[3];

    /* Wheel speed from pulse gaps. */
    for (int i = 0; i < 2; i++) {
        bool moving = wheelOut[i] != 0 && now - wheelSince[i] > blank;
        TickType_t gap;
        if (seenSince[i] != wheelSince[i]) { /* Command changed: start over. */
            seenSince[i] = wheelSince[i];
            pulseCount[i] = 0;
            interval[i] = 0;
            latched[i] = false;
        }
        if (pulses[i] > 0U) {
            if (pulseCount[i] > 0U) interval[i] = (now - lastPulseAt[i]) / pulses[i];
            lastPulseAt[i] = now;
            pulseCount[i] += pulses[i];
            latched[i] = false;
            if (wheelOut[i] != 0) sinceCollision[i] += pulses[i]; /* Driven, not coasting. */
        }
        if (!moving) continue;
        anyMoving = true;
        if (pulseCount[i] == 0U) {
            /* Never turned since the command: allow spin-up, then call it stalled. */
            if (now - wheelSince[i] > blank + pdMS_TO_TICKS(STALL_MS) && !latched[i]) {
                stallNow = true;
                latched[i] = true;
            }
            continue;
        }
        gap = now - lastPulseAt[i];
        if (interval[i] > 0U && gap > LATE_FACTOR * interval[i]) lateNow = true;
        if (gap > pdMS_TO_TICKS(STALL_MS) &&
            (interval[i] == 0U || gap > STALL_INTERVALS * interval[i]) && !latched[i]) {
            stallNow = true;
            latched[i] = true; /* Once per stall; a pulse or new command re-arms it. */
        }
    }

    /* Accelerometer: retry about once a second, calibrate while parked. */
    if (!accReady) {
        if (retry++ % (1000U / ODOM_MS) == 0U) accReady = accInit();
        failures = 0;
    } else if (!readAccel(a)) {
        if (++failures >= 10U) accReady = false;
    } else {
        failures = 0;
        float g[2] = {a[0] / ACC_COUNTS_PER_G, a[1] / ACC_COUNTS_PER_G};
        if (accCount < BIAS_SAMPLES) {
            /* Offset (tilt and sensor bias) averaged during the still period. */
            if (!settled) { accCount = 0; accSum[0] = accSum[1] = 0.0f; }
            else {
                accSum[0] += g[0];
                accSum[1] += g[1];
                if (++accCount == BIAS_SAMPLES) {
                    baseline[0] = accSum[0] / BIAS_SAMPLES;
                    baseline[1] = accSum[1] / BIAS_SAMPLES;
                }
            }
        } else {
            /* High-pass: a jolt is a sudden change from the slow baseline,
             * which also soaks up slopes and gentle speed changes. */
            float dx = g[0] - baseline[0], dy = g[1] - baseline[1];
            jolt = sqrtf(dx * dx + dy * dy);
            baseline[0] += 0.05f * dx;
            baseline[1] += 0.05f * dy;
        }
    }

    /* Ignore everything just after a command change: braking, reversing and
     * spin-up are expected. */
    bool blanked = now - wheelSince[0] <= blank || now - wheelSince[1] <= blank;
    bool armed = anyMoving && !blanked;
    overCount = jolt > IMPACT_G ? overCount + 1U : 0U;
    hardCount = jolt > HARD_IMPACT_G ? hardCount + 1U : 0U;
    if (!armed) pending = false;
    else if (overCount >= IMPACT_SAMPLES && !pending) { pending = true; impactAt = now; }
    if (pending && now - impactAt > pdMS_TO_TICKS(CONFIRM_MS)) pending = false;

    const char *why = NULL;
    if (hardCount >= IMPACT_SAMPLES) why = "hard impact";
    else if (pending && lateNow) why = "impact+slowdown";
    else if (stallNow) why = "stall";
    if (armed && why != NULL &&
        (!fired || now - collisionAt >= pdMS_TO_TICKS(REARM_MS))) {
        Event e = EVENT_COLLISION;
        collisionAt = now;
        fired = true;
        collided = true;
        collisionCount++;
        sinceCollision[0] = sinceCollision[1] = 0U;
        motionSeen = false;
        pending = false;
        xQueueSend(eventQueue, &e, 0);
#if DEBUG_PRINTS
        PRINTF("COLLISION %s\r\n", why);
#endif
    }

    /* Recovery needs the car itself to move, not just its wheels: wheels
     * slipping against a wall still pulse. With two people steering, a car
     * that is really moving almost always turns a little, and starting or
     * stopping jolts it; a stuck car shows neither. Evidence counts only
     * after the hold, so the collision's own jolt is not mistaken for it. */
    bool held = now - collisionAt >= pdMS_TO_TICKS(REARM_MS);
    turnCount = collided && held && gyroValid && fabsf(gyroRateDps) > RECOVER_TURN_DPS
                ? turnCount + 1U : 0U;
    moveJoltCount = collided && held && jolt > RECOVER_JOLT_G ? moveJoltCount + 1U : 0U;
    if (turnCount >= RECOVER_TURN_SAMPLES || moveJoltCount >= IMPACT_SAMPLES) motionSeen = true;
    if (!gyroValid && !accReady) motionSeen = true; /* Cannot tell: wheel pulses only. */
    /* The hold also keeps the server's 100 ms polling from missing it. */
    if (collided && held && motionSeen &&
        (sinceCollision[0] >= RECOVER_PULSES || sinceCollision[1] >= RECOVER_PULSES)) {
        collided = false;
#if DEBUG_PRINTS
        PRINTF("RECOVERED\r\n");
#endif
    }

    if (xSemaphoreTake(stateMutex, pdMS_TO_TICKS(2)) == pdTRUE) {
        state.collided = collided;
        state.collisionCount = collisionCount;
        if (jolt > state.joltPeakG) state.joltPeakG = jolt;
        xSemaphoreGive(stateMutex);
    }
}

/* Dead reckoning at 100 Hz: gyro Z gives heading, Hall pulses give distance.
 * Keep the car still for about 2.5 s after power-up while the gyro bias is
 * measured; the pose stays invalid until then. */
static void odometryTask(void *arg)
{
    TickType_t last = xTaskGetTickCount(), stillSince = last, stampTick = last;
    uint16_t stamp = (uint16_t)TPM2->CNT;
    bool mpuReady = false;
    unsigned retry = 0, failures = 0, biasCount = 0;
    float biasSum = 0.0f, bias = 0.0f, rate = 0.0f;
    float heading = 0.0f, x = 0.0f, y = 0.0f; /* deg CCW, cm, y to the left. */
    (void)arg;
    for (;;) {
        int16_t raw = 0;
        uint32_t l, r;
        uint16_t now;
        TickType_t nowTick;
        float dt, newRate, oldHeading, d, mid;
        bool still, settled;
        vTaskDelayUntil(&last, pdMS_TO_TICKS(ODOM_MS));
        taskENTER_CRITICAL();
        l = leftPulses; r = rightPulses;
        leftPulses = 0; rightPulses = 0;
        taskEXIT_CRITICAL();
        still = wheelOut[0] == 0 && wheelOut[1] == 0 && l == 0U && r == 0U;
        if (!still) stillSince = last;
        settled = last - stillSince >= pdMS_TO_TICKS(STILL_MS);
        {
            const uint32_t pulses[2] = {l, r};
            collisionStep(xTaskGetTickCount(), pulses, settled);
        }
        if (!mpuReady) {
            /* Retry about once a second so the debug print does not flood. */
            if (retry++ % (1000U / ODOM_MS) == 0U) mpuReady = mpuInit();
            stamp = (uint16_t)TPM2->CNT;
            stampTick = xTaskGetTickCount();
            rate = 0.0f;
            failures = 0;
            if (!mpuReady) {
                gyroValid = false;
                publishPose(false, false, heading, x, y);
                continue;
            }
        }
        /* The microsecond counter wraps every 65 ms. A scheduler pause in
         * distance() can stretch a gap toward that, so fall back to the
         * coarser tick count for long gaps. */
        now = (uint16_t)TPM2->CNT;
        nowTick = xTaskGetTickCount();
        if ((nowTick - stampTick) * portTICK_PERIOD_MS > 50U)
            dt = (float)((nowTick - stampTick) * portTICK_PERIOD_MS) * 1e-3f;
        else dt = (float)(uint16_t)(now - stamp) * 1e-6f;
        stamp = now;
        stampTick = nowTick;
        if (readGyroZ(&raw)) failures = 0;
        else if (++failures >= 10U) {
            mpuReady = false;
            gyroValid = false;
            continue;
        }
        if (biasCount < BIAS_SAMPLES) {
            /* Start over if the car moves during calibration. */
            if (!settled) { biasCount = 0; biasSum = 0.0f; }
            else if (failures == 0U) {
                biasSum += raw;
                if (++biasCount == BIAS_SAMPLES) bias = biasSum / BIAS_SAMPLES;
            }
            gyroValid = false;
            publishPose(true, false, heading, x, y);
            continue;
        }
        if (failures == 0U) {
            float centred = (float)raw - bias;
            /* While parked, slowly track bias drift; ignore large readings
             * such as the car being turned by hand. */
            if (settled && fabsf(centred) < 3.0f * GYRO_LSB_PER_DPS)
                bias += 0.01f * centred;
            newRate = ((float)raw - bias) / GYRO_LSB_PER_DPS;
            if (fabsf(newRate) < GYRO_DEADBAND_DPS) newRate = 0.0f;
        } else newRate = rate; /* Hold the last rate through a missed read. */
        oldHeading = heading;
        heading += 0.5f * (rate + newRate) * dt; /* Trapezoidal integration. */
        rate = newRate;
        gyroRateDps = newRate;
        gyroValid = true;
        /* Signed centre distance; heading at mid-step for the direction. */
        d = 0.5f * CM_PER_PULSE * ((float)l * wheelDir[0] + (float)r * wheelDir[1]);
        mid = 0.5f * (oldHeading + heading) * (3.14159265f / 180.0f);
        x += d * cosf(mid);
        y += d * sinf(mid);
        publishPose(true, true, heading, x, y);
    }
}

static void motorTask(void *arg)
{
    bool uartSeen = false;
    TickType_t commandAt = 0;
    int leftCommand = 0, rightCommand = 0;
    (void)arg;
    for (;;) {
        MotorCommand command;
        SensorState current;
        bool pressed = !(GPIOA->PDIR & (1UL << BUTTON));
        bool valid = false;
        bool fresh;
        if (xQueueReceive(commandQueue, &command, 0) == pdTRUE) {
#if DEBUG_PRINTS
            /* Commands repeat every 50 ms, so print only changes. */
            if (!uartSeen || command.left * 100 != leftCommand ||
                command.right * 100 != rightCommand) {
                static const char *const names[] = {"rev", "stop", "fwd"};
                PRINTF("ESP cmd L=%s R=%s\r\n", names[command.left + 1],
                       names[command.right + 1]);
            }
#endif
            leftCommand = command.left * 100;
            rightCommand = command.right * 100;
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
            /* The game ends only when the 5-minute timer runs out. */
            if (state.gameStarted && !state.gameEnded &&
                xTaskGetTickCount() - state.startedAt >= pdMS_TO_TICKS(GAME_MS)) {
                Event e = EVENT_FINISH;
                state.gameEnded = true;
                xQueueSend(eventQueue, &e, 0);
            }
            current = state;
            valid = true;
            xSemaphoreGive(stateMutex);
        }
        /* SW3 remains a bench test until the first valid UART command arrives. */
        if (valid && current.gameStarted && !current.gameEnded &&
            current.sensorOk) {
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
        char distanceField[12], bearingField[12], dispField[12], dispBearingField[12];
        if (xSemaphoreTake(stateMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
            current = state;
            xSemaphoreGive(stateMutex);
            /* distanceCm is unsigned, so this is never negative. */
            if (current.distanceOk)
                snprintf(distanceField, sizeof(distanceField), "%u",
                         (unsigned)current.distanceCm);
            else strcpy(distanceField, "null");
            strcpy(bearingField, "null");
            strcpy(dispField, "null");
            strcpy(dispBearingField, "null");
            if (current.poseOk) {
                /* Displacement is negative when the car is behind the start
                 * (x < 0). Its direction is then measured along the line
                 * pointing back, so it always stays within -90..90 deg,
                 * positive clockwise of the starting direction. */
                bool behind = current.xCm < 0.0f;
                float disp = sqrtf(current.xCm * current.xCm + current.yCm * current.yCm);
                tenths(bearingField, sizeof(bearingField), current.bearingDeg);
                tenths(dispField, sizeof(dispField), behind ? -disp : disp);
                /* Undefined until the car has moved. */
                if (disp >= 1.0f) {
                    float dir = behind ? atan2f(-current.yCm, -current.xCm)
                                       : atan2f(current.yCm, current.xCm);
                    tenths(dispBearingField, sizeof(dispBearingField),
                           dir * (180.0f / 3.14159265f));
                }
            }
            int n = snprintf(line, sizeof(line),
                             "{\"distance_cm\":%s,\"bearing_deg\":%s,"
                             "\"displacement_cm\":%s,\"displacement_bearing_deg\":%s,"
                             "\"collided\":%s,\"collision_count\":%lu,"
                             "\"game_ended\":%s}\n",
                             distanceField, bearingField, dispField, dispBearingField,
                             current.collided ? "true" : "false",
                             (unsigned long)current.collisionCount,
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
    commandQueue = xQueueCreate(1, sizeof(MotorCommand));
    stateMutex = xSemaphoreCreateMutex();
    if (eventQueue == NULL || commandQueue == NULL || stateMutex == NULL ||
        xTaskCreate(sensorTask, "sensors", configMINIMAL_STACK_SIZE + 200,
                    NULL, 1, NULL) != pdPASS ||
        xTaskCreate(motorTask, "motors", configMINIMAL_STACK_SIZE + 100,
                    NULL, 2, NULL) != pdPASS ||
        xTaskCreate(feedbackTask, "feedback", configMINIMAL_STACK_SIZE + 100,
                    NULL, 2, NULL) != pdPASS ||
        xTaskCreate(telemetryTask, "uart_tx", configMINIMAL_STACK_SIZE + 200,
                    NULL, 1, NULL) != pdPASS ||
        xTaskCreate(odometryTask, "odometry", configMINIMAL_STACK_SIZE + 200,
                    NULL, 3, NULL) != pdPASS) {
        stopMotors(); led(true, false);
        for (;;) { }
    }
    uartInit();
    vTaskStartScheduler();
    stopMotors();
    for (;;) { }
}
