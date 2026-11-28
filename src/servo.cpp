#include <Arduino.h>
#include <Wire.h>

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

// Защита от броска тока: угол догоняет цель плавно, серва не дёргается
// на максимальной скорости (пик тока у SG92R ~1А при рывке).
#define SERVO_RAMP_TICK_MS 10
#define SERVO_RAMP_STEP 2     // рулевые: 2°/10мс = 200°/с (90° за ~0.45с)
#define CAMERA_RAMP_STEP 1    // камера: 1°/10мс = 100°/с (плавное панорамирование)

// ===== PCA9685: свой драйвер с контролем ошибок шины =====
// Шина I2C глючит от электрического шума серв; зависшая транзакция в
// ESP32 core 2.x блокирует loop до ~1с. Поэтому: прямые записи с проверкой
// ошибок, счётчики в /api/status и автопереподключение шины при сбоях.

#define PCA9685_ADDR       0x40
#define PCA9685_MODE1      0x00
#define PCA9685_LED0_ON_L  0x06
#define PCA9685_PRESCALE   0xFE

#define MODE1_RESTART      0x80
#define MODE1_AI           0x20
#define MODE1_SLEEP        0x10

// Prescale для 50Гц: 25МГц / (4096 * 50) - 1 = 121
#define PCA9685_PRESCALE_50HZ 121

// 400кГц: транзакции в 4 раза короче, чем на 100кГц - меньше окно для глитча
#define I2C_FREQUENCY 400000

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

// Диагностика I2C (видна в /api/status)
static uint32_t i2cErrorCount = 0;
static uint32_t i2cRecoveries = 0;
static uint32_t i2cMaxWriteUs = 0;
static uint8_t  i2cErrorStreak = 0;

// ===== Низкоуровневые операции с PCA9685 =====

static bool pcaWriteReg(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(PCA9685_ADDR);
  Wire.write(reg);
  Wire.write(value);
  uint32_t t0 = micros();
  uint8_t err = Wire.endTransmission();
  uint32_t dt = micros() - t0;
  if (dt > i2cMaxWriteUs) i2cMaxWriteUs = dt;
  if (err != 0) {
    i2cErrorCount++;
    return false;
  }
  return true;
}

static bool pcaReadReg(uint8_t reg, uint8_t* out) {
  Wire.beginTransmission(PCA9685_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) {  // repeated start
    i2cErrorCount++;
    return false;
  }
  if (Wire.requestFrom((uint8_t)PCA9685_ADDR, (uint8_t)1) != 1) {
    i2cErrorCount++;
    return false;
  }
  *out = Wire.read();
  return true;
}

// ШИМ канала: 4 байта ON/OFF одной транзакцией (auto-increment включён)
static bool pcaSetPWMRaw(uint8_t channel, uint16_t on, uint16_t off) {
  Wire.beginTransmission(PCA9685_ADDR);
  Wire.write(PCA9685_LED0_ON_L + 4 * channel);
  Wire.write(on & 0xFF);
  Wire.write(on >> 8);
  Wire.write(off & 0xFF);
  Wire.write(off >> 8);
  uint32_t t0 = micros();
  uint8_t err = Wire.endTransmission();
  uint32_t dt = micros() - t0;
  if (dt > i2cMaxWriteUs) i2cMaxWriteUs = dt;
  if (err != 0) {
    i2cErrorCount++;
    return false;
  }
  return true;
}

// Инициализация PCA9685: restart -> sleep -> prescale 50Гц -> wake + auto-increment
static bool pcaInit() {
  if (!pcaWriteReg(PCA9685_MODE1, MODE1_RESTART)) return false;
  delay(10);
  uint8_t mode1 = 0;
  if (!pcaReadReg(PCA9685_MODE1, &mode1)) return false;
  if (!pcaWriteReg(PCA9685_MODE1, (mode1 & ~MODE1_RESTART) | MODE1_SLEEP)) return false;
  if (!pcaWriteReg(PCA9685_PRESCALE, PCA9685_PRESCALE_50HZ)) return false;
  if (!pcaWriteReg(PCA9685_MODE1, (mode1 & ~MODE1_SLEEP) | MODE1_AI)) return false;
  return true;
}

// Восстановление застрявшей шины (схема Linux i2c-recovery):
// 9 тактов SCL чтобы "дочасить" зависший слейв, затем STOP, реинициализация
static void i2cBusRecover() {
  i2cRecoveries++;
  Serial.println("[Servo] I2C bus stuck - recovery...");
  Wire.end();

  pinMode(I2C_SCL, OUTPUT_OPEN_DRAIN);
  pinMode(I2C_SDA, OUTPUT_OPEN_DRAIN);
  digitalWrite(I2C_SCL, HIGH);
  digitalWrite(I2C_SDA, HIGH);
  delayMicroseconds(10);

  for (int i = 0; i < 9 && digitalRead(I2C_SDA) == LOW; i++) {
    digitalWrite(I2C_SCL, LOW);  delayMicroseconds(5);
    digitalWrite(I2C_SCL, HIGH); delayMicroseconds(5);
  }
  // STOP: SDA low -> high при SCL high
  digitalWrite(I2C_SDA, LOW);  delayMicroseconds(5);
  digitalWrite(I2C_SCL, HIGH); delayMicroseconds(5);
  digitalWrite(I2C_SDA, HIGH); delayMicroseconds(5);

  Wire.begin(I2C_SDA, I2C_SCL, I2C_FREQUENCY);
  pcaInit();
  Serial.println("[Servo] I2C bus recovered");
}

// Запись ШИМ с автопереподключением шины при серии ошибок
static void pcaSetPWM(uint8_t channel, uint16_t on, uint16_t off) {
  if (pcaSetPWMRaw(channel, on, off)) {
    i2cErrorStreak = 0;
    return;
  }

  i2cErrorStreak++;
  if (i2cErrorStreak >= 3) {
    i2cErrorStreak = 0;
    i2cBusRecover();
  }
}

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
  pcaSetPWM(servoNum, 0, pulse);
}

// Непосредственная запись углов камеры в каналы 14/15
static void applyCamera(uint16_t panAngle, uint16_t tiltAngle) {
  pcaSetPWM(CAMERA_PAN_CHANNEL, 0, angleToPWM(panAngle, cameraConfig.panMin, cameraConfig.panMax));
  pcaSetPWM(CAMERA_TILT_CHANNEL, 0, angleToPWM(tiltAngle, cameraConfig.tiltMin, cameraConfig.tiltMax));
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

uint32_t servo_getI2cErrorCount() { return i2cErrorCount; }
uint32_t servo_getI2cRecoveries() { return i2cRecoveries; }
uint32_t servo_getI2cMaxWriteUs() { return i2cMaxWriteUs; }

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

  if (!Wire.begin(I2C_SDA, I2C_SCL, I2C_FREQUENCY)) {
    Serial.println("Wire init ERROR !!!");
    return;
  }
  Serial.println("I2C initialized (400kHz)");

  if (!pcaInit()) {
    Serial.println("PCA9685 init ERROR - trying bus recovery...");
    i2cBusRecover();
    if (!pcaInit()) {
      Serial.println("PCA9685 init FAILED !!!");
      return;
    }
  }
  Serial.println("PCA9685 initialized (50Hz, error-checked I2C)");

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
