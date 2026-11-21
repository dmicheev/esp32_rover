#include "rwifi.h"
#include "config.h"

#include <Arduino.h>
#include <WiFi.h>

// ===== Константы =====

#define WIFI_CONNECTION_TIMEOUT_MS 10000
#define WIFI_POLL_DELAY_MS 500

// ===== Глобальные переменные =====

static bool wifiConnected = false;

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
  return wifiConnected;
}

String wifi_getIP() {
  return WiFi.localIP().toString();
}
