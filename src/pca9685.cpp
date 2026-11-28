#include <Arduino.h>
#include <Wire.h>

#include "pca9685.h"
#include "pins.h"

// ===== Константы =====

#define PCA9685_ADDR       0x40
#define PCA9685_MODE1      0x00
#define PCA9685_LED0_ON_L  0x06
#define PCA9685_PRESCALE   0xFE

#define MODE1_RESTART      0x80
#define MODE1_AI           0x20
#define MODE1_SLEEP        0x10

// Частота кварца PCA9685, Гц (внутренний осциллятор)
#define PCA9685_OSC_HZ     25000000UL
#define PCA9685_STEPS      4096UL

// 400кГц: транзакции в 4 раза короче, чем на 100кГц - меньше окно для глитча
#define I2C_FREQUENCY 400000

// После стольких ошибок записи подряд считаем шину зависшей и переоткрываем её
#define I2C_ERROR_STREAK_LIMIT 3

// ===== Глобальные переменные =====

// Диагностика шины (видна в /api/status)
static uint32_t i2cErrorCount = 0;
static uint32_t i2cRecoveries = 0;
static uint32_t i2cMaxWriteUs = 0;
static uint8_t  i2cErrorStreak = 0;
static uint32_t pwmFrequencyHz = 50;

// ===== Низкоуровневые операции =====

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

// ШИМ канала: 4 байта ON/OFF одной транзакцией (auto-increment должен быть включён)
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

// Инициализация PCA9685: restart -> sleep -> prescale -> wake + auto-increment
static bool pcaInit() {
  uint32_t prescale = (uint32_t)(PCA9685_OSC_HZ / (PCA9685_STEPS * pwmFrequencyHz) + 0.5) - 1;

  if (!pcaWriteReg(PCA9685_MODE1, MODE1_RESTART)) return false;
  delay(10);
  uint8_t mode1 = 0;
  if (!pcaReadReg(PCA9685_MODE1, &mode1)) return false;
  if (!pcaWriteReg(PCA9685_MODE1, (mode1 & ~MODE1_RESTART) | MODE1_SLEEP)) return false;
  if (!pcaWriteReg(PCA9685_PRESCALE, (uint8_t)prescale)) return false;
  if (!pcaWriteReg(PCA9685_MODE1, (mode1 & ~MODE1_SLEEP) | MODE1_AI)) return false;
  return true;
}

// Восстановление застрявшей шины (схема Linux i2c-recovery):
// 9 тактов SCL чтобы "дочасить" зависший слейв, затем STOP, реинициализация
static void i2cBusRecover() {
  i2cRecoveries++;
  Serial.println("[PCA9685] I2C bus stuck - recovery...");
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
  Serial.println("[PCA9685] I2C bus recovered");
}

// ===== Публичные функции =====

bool pca_begin(uint32_t frequencyHz) {
  pwmFrequencyHz = frequencyHz ? frequencyHz : 50;

  if (!Wire.begin(I2C_SDA, I2C_SCL, I2C_FREQUENCY)) {
    Serial.println("[PCA9685] Wire init ERROR !!!");
    return false;
  }

  if (!pcaInit()) {
    Serial.println("[PCA9685] init ERROR - trying bus recovery...");
    i2cBusRecover();
    if (!pcaInit()) {
      Serial.println("[PCA9685] init FAILED !!!");
      return false;
    }
  }

  Serial.printf("[PCA9685] initialized (I2C 400kHz, PWM %uHz)\n", (unsigned)pwmFrequencyHz);
  return true;
}

void pca_setPWM(uint8_t channel, uint16_t on, uint16_t off) {
  if (pcaSetPWMRaw(channel, on, off)) {
    i2cErrorStreak = 0;
    return;
  }

  i2cErrorStreak++;
  if (i2cErrorStreak >= I2C_ERROR_STREAK_LIMIT) {
    i2cErrorStreak = 0;
    i2cBusRecover();
  }
}

uint32_t pca_getI2cErrorCount() { return i2cErrorCount; }
uint32_t pca_getI2cRecoveries() { return i2cRecoveries; }
uint32_t pca_getI2cMaxWriteUs() { return i2cMaxWriteUs; }
