#include <Arduino.h>

#include "dcmotor.h"
#include "pins.h"

// ===== Константы =====

#define MOTOR_SPEED_MIN -255
#define MOTOR_SPEED_MAX 255

// Защита от броска тока при резкой смене скорости/направления.
// Реверс идёт в 3 фазы:
//   1) тормоз к нулю в режиме coast (безопасно), через ноль не перескакиваем;
//   2) ПАУЗА на нуле - мотор накатом гасит вращение (обратную ЭМФ);
//      иначе ток = (V*duty + ЭДС)/R огромен даже на малом duty;
//   3) медленный разгон в новую сторону.
// Обычное изменение скорости в ту же сторону - просто шаг за тик.
// Настройки подбираются под блок питания (тест: полный вперёд -> полный назад).
#define MOTOR_RAMP_TICK_MS 5
#define MOTOR_RAMP_STEP 25          // обычное изменение за тик (255 за ~51мс)
#define MOTOR_RAMP_ACCEL_STEP 15    // разгон ПОСЛЕ реверса - медленнее
#define MOTOR_RAMP_DECEL_STEP 40    // тормоз к нулю - быстрее (coast безопасен)
#define MOTOR_REVERSAL_PAUSE_MS 300 // пауза на нуле при смене направления

// ===== Структуры данных =====

struct MotorPins {
  int pinA;
  int pinB;
};

// speed = ФАКТИЧЕСКИ применённая к ШИМ скорость (догоняет targetSpeeds)
struct MotorState {
  int speed;
  MotorPins pins;
  unsigned long reversalAllowedMs; // время, после которого разрешён ШИМ после реверса
  int lastMoveDir;                 // -1/0/+1 - последнее ненулевое направление
  bool reversing;                  // фаза 3: плавный разгон после реверса ещё идёт
};

// ===== Глобальные переменные =====

static MotorState motors[MOTOR_COUNT] = {
  {0, {A_IA, A_IB}, 0, 0, false},  // Motor A
  {0, {B_IA, B_IB}, 0, 0, false},  // Motor B
  {0, {C_IA, C_IB}, 0, 0, false},  // Motor C
  {0, {D_IA, D_IB}, 0, 0, false}   // Motor D
};

// Целевые скорости (то, что запросили). Применяются плавно в motor_loop()
static int targetSpeeds[MOTOR_COUNT] = {0, 0, 0, 0};
static unsigned long lastRampTickMs = 0;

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

// Запрос скорости мотора по индексу (0=A .. 3=D).
// Применяется НЕ сразу, а плавно в motor_loop() - защита от броска тока.
static void setMotorSpeedAt(int index, int speed) {
  if (index < 0 || index >= MOTOR_COUNT) return;

  int clamped = constrain(speed, MOTOR_SPEED_MIN, MOTOR_SPEED_MAX);
  if (targetSpeeds[index] != clamped) {
    targetSpeeds[index] = clamped;
    Serial.printf("Motor %c target: %d\n", 'A' + index, clamped);
  }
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
  Serial.println("DC motors initialized (A, B, C, D), ramp protection active");
}

// Плавное применение скоростей (вызывать из loop()).
// Экстренный стоп (motor_stopAll) обходит ramp и срабатывает мгновенно.
void motor_loop() {
  unsigned long now = millis();
  if ((now - lastRampTickMs) < MOTOR_RAMP_TICK_MS) return;
  lastRampTickMs = now;

  for (int i = 0; i < MOTOR_COUNT; i++) {
    MotorState& m = motors[i];
    int current = m.speed;
    int target = targetSpeeds[i];
    if (current == target) {
      m.reversing = false;
      continue;
    }

    int dir = (current > 0) ? 1 : (current < 0 ? -1 : 0);
    int tdir = (target > 0) ? 1 : (target < 0 ? -1 : 0);

    // Реверс: цель противоположна последнему ненулевому направлению
    bool flip = (tdir != 0 && m.lastMoveDir != 0 && tdir != m.lastMoveDir);

    int step = MOTOR_RAMP_STEP;
    bool clampAtZero = false;

    if (flip && !m.reversing && dir != 0) {
      // Фаза 1: тормоз к нулю (coast безопасен), ноль не пересекаем
      step = MOTOR_RAMP_DECEL_STEP;
      clampAtZero = true;
    } else if (flip && !m.reversing && dir == 0) {
      // Фаза 2: стоим на нуле перед реверсом - пауза на спад обратной ЭМФ
      if (m.reversalAllowedMs == 0) {
        m.reversalAllowedMs = now + MOTOR_REVERSAL_PAUSE_MS;
        continue;
      }
      if ((long)(now - m.reversalAllowedMs) < 0) continue;
      m.reversalAllowedMs = 0;
      m.reversing = true;
      step = MOTOR_RAMP_ACCEL_STEP;
    } else if (m.reversing) {
      if (tdir != 0 && tdir == m.lastMoveDir) {
        // Фаза 3: плавный разгон в новую сторону
        step = MOTOR_RAMP_ACCEL_STEP;
      } else {
        // Цель сменилась обратно - откат в обычный режим
        m.reversing = false;
        m.reversalAllowedMs = 0;
      }
    } else {
      // Обычное движение в ту же сторону или с места
      m.reversalAllowedMs = 0;
    }

    int delta = target - current;
    if (delta > step) delta = step;
    else if (delta < -step) delta = -step;

    int next = current + delta;
    if (clampAtZero) {
      // Тормоз для реверса останавливается ровно на нуле
      if (dir > 0 && next < 0) next = 0;
      if (dir < 0 && next > 0) next = 0;
    }

    m.speed = next;
    applyMotorSpeed(m, next);

    if (next != 0) {
      m.lastMoveDir = (next > 0) ? 1 : -1;
    }
  }
}

void motor_setSpeedA(int speed) { setMotorSpeedAt(0, speed); }
void motor_setSpeedB(int speed) { setMotorSpeedAt(1, speed); }
void motor_setSpeedC(int speed) { setMotorSpeedAt(2, speed); }
void motor_setSpeedD(int speed) { setMotorSpeedAt(3, speed); }

int motor_getSpeedA() { return getMotorSpeedAt(0); }
int motor_getSpeedB() { return getMotorSpeedAt(1); }
int motor_getSpeedC() { return getMotorSpeedAt(2); }
int motor_getSpeedD() { return getMotorSpeedAt(3); }

// Экстренная остановка: МГНОВЕННО, без ramp (безопасность важнее плавности).
// lastMoveDir НЕ сбрасываем: команда реверса сразу после стопа всё ещё
// получит защиту (тормоз -> пауза -> медленный разгон).
void motor_stopAll() {
  for (int i = 0; i < MOTOR_COUNT; i++) {
    targetSpeeds[i] = 0;
    motors[i].speed = 0;
    motors[i].reversing = false;
    motors[i].reversalAllowedMs = 0;
    analogWrite(motors[i].pins.pinA, 0);
    analogWrite(motors[i].pins.pinB, 0);
  }
  Serial.println("All motors stopped (A, B, C, D)");
}
