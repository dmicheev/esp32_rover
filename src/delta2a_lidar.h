#ifndef _DELTA2A_LIDAR_H
#define _DELTA2A_LIDAR_H

#include <Arduino.h>

// ===== Лидар Delta-2A (3irobotics, UART-протокол SDK) =====
// Перенос драйвера из проекта esp32_S3_lidar: приём 8N1 на LIDAR_UART_RX,
// разбор секторных кадров 0xAD/0xAE, сборка полного оборота в двойной буфер.
// Подробности протокола: DELTA2A_LIDAR.md в корне esp32_S3.

// Инициализация UART1 (буфер 4096 байт ДО begin) и запуск приёма
void delta2a_init();

// Чтение потока UART и разбор кадров - вызывается ЗАДАЧЕЙ СТРИМА (ws_stream.cpp)
// с приоритетом выше loop(): приём не проседает при OTA/длинных HTTP-ответах.
// (кадры приходят каждые ~40-60 мс, дефолтный буфер 256 байт переполняется за ~22 мс)
void delta2a_loop();

// (задача стрима) Появился новый завершённый оборот с последней проверки.
// Флаг одноразовый - сбрасывается при чтении; используется для рассылки WebSocket.
bool delta2a_hasNewRevolution();

// (задача стрима) Потолок размера JSON одного оборота при limit=800 (~20 КБ) -
// столько должен вмещать буфер для delta2a_formatScanJson
constexpr size_t DELTA2A_SCAN_JSON_MAX = 24 * 800 + 512;

// Последний завершённый оборот существует (есть точки)
bool delta2a_isReady();

// Возраст последнего завершённого оборота, мс (ULONG_MAX - данных ещё не было)
unsigned long delta2a_scanAgeMs();

// Статистика для /api/status и /api/lidar
uint32_t delta2a_getByteCount();       // всего байт от лидара (0 = линия электрически мертва)
uint32_t delta2a_getRevolutionCount(); // завершённых оборотов
float    delta2a_getSpeedRps();        // текущая скорость вращения, об/с (4-10 норма)
int      delta2a_getRxPin();           // GPIO приёма (для ответов API)
uint32_t delta2a_getBaud();            // фактическая скорость UART

// Сборка JSON ответа GET /api/lidar: последний оборот, даунсемплированный до
// maxPoints точек (каждая N-я), + метаданные и статистика.
// ПОТОКОБЕЗОПАСНО: копирует оборот под spinlock (приём идёт в другой задаче).
// @param out     сюда пишется готовый JSON
// @param maxPoints  предел точек в ответе (зажимается внутри разумными границами)
// @return false, если завершённых оборотов ещё нет (out не заполняется)
bool delta2a_buildScanJson(String& out, size_t maxPoints);

// Формат JSON оборота в готовый буфер вызывающего (тот же формат, что и
// /api/lidar). ВНИМАНИЕ: вызывать ТОЛЬКО из задачи приёма лидара - читает
// done-буфер напрямую, задача стрима и есть единственный писатель.
// @return длина записанного JSON (0 = данных нет / буфер мал)
size_t delta2a_formatScanJson(char* buf, size_t bufSize, size_t maxPoints);

#endif