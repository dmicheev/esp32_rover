#ifndef _SERVO_H
#define _SERVO_H

#include <stdint.h>

// Количество рулевых сервоприводов (каналы PCA9685 0-3)
// Каналы 14/15 заняты камерой, 4-13 свободны
#define NUM_DRIVE_SERVOS 4

// Инициализация сервоприводов
void servo_init();

// Плавное применение углов - защита от броска тока (вызывать из loop()).
// Рулевые 200°/с, камера 100°/с; серва не дёргается на максимальной скорости.
void servo_loop();

// Установка угла сервопривода (для API)
// Аппаратный ход зажимается в диапазон, см. SERVO_ANGLE_MIN/MAX в servo.cpp
void servo_setAngle(uint8_t servoNum, uint16_t angle);

// Получение фактического (после зажатия) угла сервопривода
uint16_t servo_getAngle(uint8_t servoNum);

// Диагностика I2C-шины (видна в /api/status)
uint32_t servo_getI2cErrorCount();
uint32_t servo_getI2cRecoveries();
uint32_t servo_getI2cMaxWriteUs();

// ===== Функции для управления камерой (SG92R 180°) =====

// Установка угла камеры (Pan/Tilt) в градусах (0-180)
void camera_setAngle(uint16_t panAngle, uint16_t tiltAngle);

// Получение текущих углов камеры
void camera_getAngle(uint16_t* panAngle, uint16_t* tiltAngle);

// Установка точного значения PWM для камеры (для совместимости с API)
void camera_setPWM(uint16_t panPWM, uint16_t tiltPWM);

// Получение последних установленных значений PWM камеры
void camera_getPWM(uint16_t* panPWM, uint16_t* tiltPWM);

#endif
