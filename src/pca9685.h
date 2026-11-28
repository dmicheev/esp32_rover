#ifndef _PCA9685_H
#define _PCA9685_H

#include <stdint.h>

// Свой отказоустойчивый драйвер PCA9685 (Adafruit не используется).
// Шина I2C глючит от шума серв; зависшая транзакция в ESP32 core 2.x
// блокирует loop до ~1с, поэтому здесь прямые записи с проверкой ошибок,
// автопереподключение шины (схема Linux i2c-recovery) и счётчики диагностики.

// Инициализация шины I2C (пины I2C_SDA/I2C_SCL из pins.h, 400кГц)
// и PCA9685 @0x40 с частотой ШИМ frequencyHz (например 50 для серв).
bool pca_begin(uint32_t frequencyHz);

// ШИМ канала 0..15: выход включён при счёте `on`, выключен при `off` (0..4095).
// Запись с проверкой ошибок шины; при серии сбоев - автопереподключение I2C.
void pca_setPWM(uint8_t channel, uint16_t on, uint16_t off);

// Диагностика шины (видна в /api/status)
uint32_t pca_getI2cErrorCount();
uint32_t pca_getI2cRecoveries();
uint32_t pca_getI2cMaxWriteUs();

#endif
