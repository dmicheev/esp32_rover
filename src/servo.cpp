#include <Arduino.h>
#include <Wire.h>

#include "pins.h"
#include "pca9685.h"
#include "servo.h"

// ===== Константы =====

#define CAMERA_PAN_CHANNEL  14
#define CAMERA_TILT_CHANNEL 15

// Физический ход рулевых сервоприводов (меньше электрических 0-180)
#define SERVO_ANGLE_MIN 20
#define SERVO_ANGLE_MAX 160

// SG92R 180°: типичные значения PWM для 50Hz
#define SG92R_PWM_MIN 140
#define SG92R_PWM_MAX 480

// Сервоприводы - коррекция углов (0-3)
#define SERVO_CORRECTION {-5, -13, -8, -20}

// Защита от броска тока: угол догоняет цель плавно, серва не дёргается
// на максимальной скорости (пик тока у SG92R ~1А при рывке).
#define SERVO_RAMP_TICK_MS 10
#define SERVO_RAMP_STEP 2     // рулевые: 2°/10мс = 200°/с (90° за ~0.45с)
#define CAMERA_RAMP_STEP 1    // камера: 1°/10мс = 100°/с (плавное панорамирование)

// ===== Структуры данных =====

// currentAngle = ФАКТИЧЕСКИ применённый к ШИМ угол (догоняет targetAngle)
struct ServoConfig {
  uint16_t currentAngle;
  uint16_t targetAngle;
};

// Углы камеры: фактические (применённые к ШИМ) догоняют целевые
struct CameraConfig {
  uint16_t panAngle;
  uint16_t tiltAngle;
  uint16_t panTarget;
  uint16_t tiltTarget;
  uint16_t panMin;
  uint16_t panMax;
  uint16_t tiltMin;
  uint16_t tiltMax;
};

// ===== Глобальные переменные =====

ServoConfig servoConfigs[NUM_DRIVE_SERVOS];
int correction[NUM_DRIVE_SERVOS] = SERVO_CORRECTION;

CameraConfig cameraConfig = {
  .panAngle = 90,
  .tiltAngle = 90,
  .panTarget = 90,
  .tiltTarget = 90,
  .panMin = SG92R_PWM_MIN,
  .panMax = SG92R_PWM_MAX,
  .tiltMin = SG92R_PWM_MIN,
  .tiltMax = SG92R_PWM_MAX,
};

// ===== Вспомогательные функции =====

// Проверка валидности номера рулевого сервопривода
static bool isValidServoNum(uint8_t servoNum) {
  return servoNum < NUM_DRIVE_SERVOS;
}

// Преобразование угла (0-180) в PWM значение
static uint16_t angleToPWM(uint16_t angle, uint16_t minPWM, uint16_t maxPWM) {
  return map(angle, 0, 180, minPWM, maxPWM);
}

// Непосредственная запись угла в канал PCA9685 (с учётом коррекции)
static void applyDriveServo(uint8_t servoNum, uint16_t angle) {
  int realAngle = angle + correction[servoNum];
  uint16_t pulse = map(realAngle, 0, 180, SG92R_PWM_MIN, SG92R_PWM_MAX);
  pca_setPWM(servoNum, 0, pulse);
}

// Непосредственная запись углов камеры в каналы 14/15
static void applyCamera(uint16_t panAngle, uint16_t tiltAngle) {
  pca_setPWM(CAMERA_PAN_CHANNEL, 0, angleToPWM(panAngle, cameraConfig.panMin, cameraConfig.panMax));
  pca_setPWM(CAMERA_TILT_CHANNEL, 0, angleToPWM(tiltAngle, cameraConfig.tiltMin, cameraConfig.tiltMax));
}

// ===== Публичные функции API =====

void servo_setAngle(uint8_t servoNum, uint16_t angle) {
  if (!isValidServoNum(servoNum)) {
    Serial.printf("Error: Servo number %u out of range (0-%d)\n", servoNum, NUM_DRIVE_SERVOS - 1);
    return;
  }

  if (angle < SERVO_ANGLE_MIN || angle > SERVO_ANGLE_MAX) {
    Serial.printf("Servo %u: angle %u outside hardware range (%d-%d), clamping\n",
                  servoNum, angle, SERVO_ANGLE_MIN, SERVO_ANGLE_MAX);
  }

  angle = constrain(angle, SERVO_ANGLE_MIN, SERVO_ANGLE_MAX);
  servoConfigs[servoNum].targetAngle = angle;
}

uint16_t servo_getAngle(uint8_t servoNum) {
  if (!isValidServoNum(servoNum)) return 0;
  return servoConfigs[servoNum].currentAngle;
}

// ===== Функции управления камерой =====

void camera_setAngle(uint16_t panAngle, uint16_t tiltAngle) {
  cameraConfig.panTarget = constrain(panAngle, 0, 180);
  cameraConfig.tiltTarget = constrain(tiltAngle, 0, 180);
}

void camera_getAngle(uint16_t* panAngle, uint16_t* tiltAngle) {
  if (panAngle) *panAngle = cameraConfig.panAngle;
  if (tiltAngle) *tiltAngle = cameraConfig.tiltAngle;
}

// Легаси: сырой PWM переводится в эквивалентный угол и едёт тем же плавным ramp-ом
void camera_setPWM(uint16_t panPWM, uint16_t tiltPWM) {
  panPWM = constrain(panPWM, cameraConfig.panMin, cameraConfig.panMax);
  tiltPWM = constrain(tiltPWM, cameraConfig.tiltMin, cameraConfig.tiltMax);

  cameraConfig.panTarget = map(panPWM, cameraConfig.panMin, cameraConfig.panMax, 0, 180);
  cameraConfig.tiltTarget = map(tiltPWM, cameraConfig.tiltMin, cameraConfig.tiltMax, 0, 180);
}

void camera_getPWM(uint16_t* panPWM, uint16_t* tiltPWM) {
  // PWM вычисляется из фактического (применённого) угла
  if (panPWM) *panPWM = angleToPWM(cameraConfig.panAngle, cameraConfig.panMin, cameraConfig.panMax);
  if (tiltPWM) *tiltPWM = angleToPWM(cameraConfig.tiltAngle, cameraConfig.tiltMin, cameraConfig.tiltMax);
}

// ===== Плавное применение углов (вызывать из loop()) =====

void servo_loop() {
  static unsigned long lastRampTickMs = 0;
  unsigned long now = millis();
  if ((now - lastRampTickMs) < SERVO_RAMP_TICK_MS) return;
  lastRampTickMs = now;

  for (int i = 0; i < NUM_DRIVE_SERVOS; i++) {
    ServoConfig& s = servoConfigs[i];
    if (s.currentAngle == s.targetAngle) continue;

    int delta = (int)s.targetAngle - (int)s.currentAngle;
    if (delta > SERVO_RAMP_STEP) delta = SERVO_RAMP_STEP;
    else if (delta < -SERVO_RAMP_STEP) delta = -SERVO_RAMP_STEP;

    s.currentAngle += delta;
    applyDriveServo(i, s.currentAngle);
  }

  // Камера: оба канала за один тик, если есть движение
  bool panMoved = (cameraConfig.panAngle != cameraConfig.panTarget);
  bool tiltMoved = (cameraConfig.tiltAngle != cameraConfig.tiltTarget);
  if (panMoved || tiltMoved) {
    if (panMoved) {
      int delta = (int)cameraConfig.panTarget - (int)cameraConfig.panAngle;
      if (delta > CAMERA_RAMP_STEP) delta = CAMERA_RAMP_STEP;
      else if (delta < -CAMERA_RAMP_STEP) delta = -CAMERA_RAMP_STEP;
      cameraConfig.panAngle += delta;
    }
    if (tiltMoved) {
      int delta = (int)cameraConfig.tiltTarget - (int)cameraConfig.tiltAngle;
      if (delta > CAMERA_RAMP_STEP) delta = CAMERA_RAMP_STEP;
      else if (delta < -CAMERA_RAMP_STEP) delta = -CAMERA_RAMP_STEP;
      cameraConfig.tiltAngle += delta;
    }
    applyCamera(cameraConfig.panAngle, cameraConfig.tiltAngle);
  }
}

// ===== Инициализация =====

void servo_init() {

  Serial.println("\n\n=== ESP32-S3 + PCA9685 Servo Controller ===");

  // Шина I2C и чип инициализирует модуль pca9685 (с контролем ошибок шины)
  if (!pca_begin(50)) {
    Serial.println("PCA9685 init FAILED !!!");
    return;
  }

  // При загрузке сервы ставятся в 90° сразу (без ramp - робот ещё стоит)
  Serial.println("\nInitializing servos to 90°...");
  for (int i = 0; i < NUM_DRIVE_SERVOS; i++) {
    servoConfigs[i].currentAngle = 90;
    servoConfigs[i].targetAngle = 90;
    applyDriveServo(i, 90);
    delay(100);
  }

  cameraConfig.panAngle = cameraConfig.panTarget = 90;
  cameraConfig.tiltAngle = cameraConfig.tiltTarget = 90;
  applyCamera(90, 90);

  Serial.println("\n=== System Ready ===");
}
