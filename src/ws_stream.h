#ifndef _WS_STREAM_H
#define _WS_STREAM_H

#include <Arduino.h>

// ===== WebSocket-стрим оборотов лидара + задача приёма лидара =====
//
// Зачем: HTTP-поллинг /api/lidar = новое TCP-соединение на каждый запрос
// (WebServer однопоточный, connection-per-request, пул lwIP всего 16 PCB).
// WebSocket - одно долгоживущее соединение на вкладку, обороты уходят push-ом
// с частотой вращения лидара (~5-10 Гц вместо 2 Гц поллинга). Браузер ходит
// напрямую на WS_STREAM_PORT, минуя Next-прокси (прецедент - MJPEG-камера).
//
// Здесь же живёт задача приёма UART-потока лидара (delta2a_loop): приоритет
// выше loop(), поэтому приём не проседает при OTA/длинных HTTP-ответах, а
// блокировка стрима (клиент не читает) не задевает моторы/сервы/HTTP.
//
// stream_init() вызывается из setup() ПОСЛЕ delta2a_init() и wifi_init().
// Из loop() ничего вызывать не нужно - всё живёт в своей задаче.

// Запуск задачи стрима и WebSocket-сервера на WS_STREAM_PORT (config.h)
void stream_init();

// Диагностика для /api/status
uint32_t stream_clientCount();   // подключённых WebSocket-клиентов
uint32_t stream_sentCount();     // сообщений отправлено с момента старта

#endif
