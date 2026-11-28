#ifndef _RWIFI_H
#define _RWIFI_H

#include <Arduino.h>

// Инициализация WiFi (STA)
void wifi_init();

// Периодическая проверка и автопереподключение (вызывать в loop)
void wifi_loop();

// Проверка подключения WiFi (живой статус, не только результат init)
bool wifi_isConnected();

// Получение IP адреса (STA)
String wifi_getIP();

// Уровень сигнала WiFi (dBm)
int wifi_getRSSI();

#endif
