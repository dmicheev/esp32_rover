#include <Arduino.h>

#include "dcmotor.h"
#include "pins.h"

// ===== Константы =====

#define MOTOR_SPEED_MIN -255
#define MOTOR_SPEED_MAX 255

// ===== Структуры данных =====

struct MotorPins {
  int pinA;
  int pinB;
};

struct MotorState {
  int speed;
  MotorPins pins;
};

// ===== Глобальные переменные =====

static MotorState motors[MOTOR_COUNT] = {
  {0, {A_IA, A_IB}},  // Motor A
  {0, {B_IA, B_IB}},  // Motor B
  {0, {C_IA, C_IB}},  // Motor C
  {0, {D_IA, D_IB}}   // Motor D
};

// ===== Вспомогательные функции =====

// Установка ШИМ на пины одного мотора по знаку скорости
static void applyMotorSpeed(const MotorState& motor, int speed) {
  speed = constrain(speed, MOTOR_SPEED_MIN, MOTOR_SPEED_MAX);

  if (speed > 0) {
    analogWrite(motor.pins.pinA, speed);
    analogWrite(motor.pins.pinB, 0);
  } else if (speed < 0) {
    analogWrite(motor.pins.pinA, 0);
    analogWrite(motor.pins.pinB, -speed);
  } else {
    analogWrite(motor.pins.pinA, 0);
    analogWrite(motor.pins.pinB, 0);
  }
}

// Установка скорости мотора по индексу (0=A .. 3=D)
static void setMotorSpeedAt(int index, int speed) {
  if (index < 0 || index >= MOTOR_COUNT) return;
  motors[index].speed = constrain(speed, MOTOR_SPEED_MIN, MOTOR_SPEED_MAX);
  applyMotorSpeed(motors[index], speed);
  Serial.printf("Motor %c speed: %d\n", 'A' + index, motors[index].speed);
}

static int getMotorSpeedAt(int index) {
  return (index >= 0 && index < MOTOR_COUNT) ? motors[index].speed : 0;
}

// ===== Публичные функции =====

void dc_init() {
  for (int i = 0; i < MOTOR_COUNT; i++) {
    pinMode(motors[i].pins.pinA, OUTPUT);
    pinMode(motors[i].pins.pinB, OUTPUT);
  }

  motor_stopAll();
  Serial.println("DC motors initialized (A, B, C, D)");
}

void motor_setSpeedA(int speed) { setMotorSpeedAt(0, speed); }
void motor_setSpeedB(int speed) { setMotorSpeedAt(1, speed); }
void motor_setSpeedC(int speed) { setMotorSpeedAt(2, speed); }
void motor_setSpeedD(int speed) { setMotorSpeedAt(3, speed); }

int motor_getSpeedA() { return getMotorSpeedAt(0); }
int motor_getSpeedB() { return getMotorSpeedAt(1); }
int motor_getSpeedC() { return getMotorSpeedAt(2); }
int motor_getSpeedD() { return getMotorSpeedAt(3); }

void motor_stopAll() {
  for (int i = 0; i < MOTOR_COUNT; i++) {
    motors[i].speed = 0;
    analogWrite(motors[i].pins.pinA, 0);
    analogWrite(motors[i].pins.pinB, 0);
  }
  Serial.println("All motors stopped (A, B, C, D)");
}
