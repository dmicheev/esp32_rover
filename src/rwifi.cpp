#include "rwifi.h"
#include "config.h"

#include <Arduino.h>
#include <WiFi.h>

// ===== Константы =====

#define WIFI_CONNECTION_TIMEOUT_MS 10000
#define WIFI_POLL_DELAY_MS 500
#define WIFI_RECONNECT_CHECK_MS 5000

// ===== Глобальные переменные =====

static bool wifiConnected = false;
static unsigned long lastReconnectAttemptMs = 0;
static bool lastLoopStateConnected = true;

// ===== Публичные функции =====

void wifi_init() {
  Serial.println("\n=== WiFi Initialization ===");
  unsigned long start = millis();

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  while (WiFi.status() != WL_CONNECTED &&
         (millis() - start) < WIFI_CONNECTION_TIMEOUT_MS) {
    delay(WIFI_POLL_DELAY_MS);
    Serial.print(".");
  }

  wifiConnected = (WiFi.status() == WL_CONNECTED);
  if (wifiConnected) {
    // Модемный sleep выключаем: WiFi будится между маячками и добавляет рывки
    // латентности TCP/WebSocket. Для ровера (питание от бортовой сети) экономия
    // неактуальна, а ровный отклик важнее (старый лидар-проект делал так же).
    WiFi.setSleep(false);
    Serial.println("\nWiFi connected successfully!");
    Serial.print("IP address: ");
    Serial.println(WiFi.localIP());
    Serial.print("MAC address: ");
    Serial.println(WiFi.macAddress());
  } else {
    Serial.println("\nWiFi connection timeout!");
  }

  Serial.print("WiFi initialization took ");
  Serial.print(millis() - start);
  Serial.println(" ms");
  Serial.println("===========================\n");
}

bool wifi_isConnected() {
  // Живой статус: WiFi мог отвалиться после init - не верим кэшу
  wifiConnected = (WiFi.status() == WL_CONNECTED);
  return wifiConnected;
}

void wifi_loop() {
  bool connected = (WiFi.status() == WL_CONNECTED);

  // Логируем только смену состояния, чтобы не спамить в Serial
  if (connected != lastLoopStateConnected) {
    if (connected) {
      Serial.println("[WiFi] Соединение восстановлено");
      Serial.print("[WiFi] IP: ");
      Serial.println(WiFi.localIP());
    } else {
      Serial.println("[WiFi] Соединение потеряно - включаю автопереподключение");
    }
    lastLoopStateConnected = connected;
  }

  if (!connected && (millis() - lastReconnectAttemptMs) >= WIFI_RECONNECT_CHECK_MS) {
    lastReconnectAttemptMs = millis();
    Serial.println("[WiFi] Попытка переподключения...");
    WiFi.reconnect();
  }
}

String wifi_getIP() {
  return WiFi.localIP().toString();
}

int wifi_getRSSI() {
  return WiFi.RSSI();
}
