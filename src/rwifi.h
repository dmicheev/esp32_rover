#ifndef _RWIFI_H
#define _RWIFI_H

#include <Arduino.h>

// Инициализация WiFi (STA)
void wifi_init();

// Проверка подключения WiFi
bool wifi_isConnected();

// Получение IP адреса (STA)
String wifi_getIP();

#endif
