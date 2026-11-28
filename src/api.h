#ifndef _API_H
#define _API_H

#include <Arduino.h>

// Инициализация API сервера
void api_init();

// Обработка клиентских запросов (должна вызываться в loop)
void api_loop();

// Причина последнего сброса ESP32 (например "brownout" при просадке питания)
String api_resetReason();

#endif
