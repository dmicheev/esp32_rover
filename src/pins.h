#ifndef _PINS_H
#define _PINS_H

// 1 I2C контроллер на нем SERVO
#define I2C_SDA 8
#define I2C_SCL 9

// 2 I2C контроллер на нем LIDAR
#define I2C2_SDA 8
#define I2C2_SCL 9

// Пины для управления моторами
// Мотор A
#define A_IA 14  // Канал A вперёд
#define A_IB 13   // Канал A назад

// Мотор B
#define B_IA 12  // Канал B вперёд
#define B_IB 11  // Канал B назад

// Мотор C
#define C_IA 18  // Канал C вперёд
#define C_IB 17   // Канал C назад

// Мотор D
#define D_IA 16  // Канал D вперёд
#define D_IB 15  // Канал D назад

// Лидар Delta-2A: TX лидара -> RX1 (UART1).
// Протокол симплексный (лидар только передаёт), TX ESP32 не подключается.
// Пин 18 занят мотором C, поэтому RX1 назначен на GPIO47 (свободный digital IO платы gen4-ESP32).
#define LIDAR_UART_RX 47

#endif