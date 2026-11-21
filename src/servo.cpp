#include <Wire.h>
#include <Adafruit_PWMServoDriver.h>

#include "pins.h"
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

// ===== Глобальные объекты =====

Adafruit_PWMServoDriver pwm = Adafruit_PWMServoDriver(0x40, Wire);

// ===== Структуры данных =====

struct ServoConfig {
  uint16_t currentAngle;
};

// Конфиг камеры всегда отражает последнюю команду, отправленную в каналы 14/15
struct CameraConfig {
  uint16_t panAngle;
  uint16_t tiltAngle;
  uint16_t panPwm;
  uint16_t tiltPwm;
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
  .panPwm = 0,
  .tiltPwm = 0,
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
  int realAngle = angle + correction[servoNum];

  uint16_t pulse = map(realAngle, 0, 180, SG92R_PWM_MIN, SG92R_PWM_MAX);

  pwm.setPWM(servoNum, 0, pulse);
  servoConfigs[servoNum].currentAngle = angle;
}

uint16_t servo_getAngle(uint8_t servoNum) {
  if (!isValidServoNum(servoNum)) return 0;
  return servoConfigs[servoNum].currentAngle;
}

// ===== Функции управления камерой =====

void camera_setAngle(uint16_t panAngle, uint16_t tiltAngle) {
  panAngle = constrain(panAngle, 0, 180);
  tiltAngle = constrain(tiltAngle, 0, 180);

  cameraConfig.panPwm = angleToPWM(panAngle, cameraConfig.panMin, cameraConfig.panMax);
  cameraConfig.tiltPwm = angleToPWM(tiltAngle, cameraConfig.tiltMin, cameraConfig.tiltMax);

  pwm.setPWM(CAMERA_PAN_CHANNEL, 0, cameraConfig.panPwm);
  pwm.setPWM(CAMERA_TILT_CHANNEL, 0, cameraConfig.tiltPwm);

  cameraConfig.panAngle = panAngle;
  cameraConfig.tiltAngle = tiltAngle;
}

void camera_getAngle(uint16_t* panAngle, uint16_t* tiltAngle) {
  if (panAngle) *panAngle = cameraConfig.panAngle;
  if (tiltAngle) *tiltAngle = cameraConfig.tiltAngle;
}

void camera_setPWM(uint16_t panPWM, uint16_t tiltPWM) {
  cameraConfig.panPwm = constrain(panPWM, cameraConfig.panMin, cameraConfig.panMax);
  cameraConfig.tiltPwm = constrain(tiltPWM, cameraConfig.tiltMin, cameraConfig.tiltMax);

  pwm.setPWM(CAMERA_PAN_CHANNEL, 0, cameraConfig.panPwm);
  pwm.setPWM(CAMERA_TILT_CHANNEL, 0, cameraConfig.tiltPwm);
}

void camera_getPWM(uint16_t* panPWM, uint16_t* tiltPWM) {
  if (panPWM) *panPWM = cameraConfig.panPwm;
  if (tiltPWM) *tiltPWM = cameraConfig.tiltPwm;
}

// ===== Инициализация =====

void servo_init() {

  Serial.println("\n\n=== ESP32-S3 + PCA9685 Servo Controller ===");

  if (!Wire.begin(I2C_SDA, I2C_SCL)) {
    Serial.println("Wire init ERROR !!!");
    return;
  }
  Serial.println("I2C initialized");

  if (!pwm.begin()) {
    Serial.println("PWM init ERROR !!!");
    return;
  }
  Serial.println("PCA9685 initialized");

  pwm.setPWMFreq(50);
  Serial.println("PWM frequency set to 50Hz");

  for (int i = 0; i < NUM_DRIVE_SERVOS; i++) {
    servoConfigs[i].currentAngle = 0;
  }

  Serial.println("\nInitializing servos to 90°...");
  for (int i = 0; i < NUM_DRIVE_SERVOS; i++) {
    servo_setAngle(i, 90);
    delay(100);
  }

  camera_setAngle(90, 90);

  Serial.println("\n=== System Ready ===");
}
