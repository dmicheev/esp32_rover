#include <Arduino.h>

#include "rwifi.h"
#include "api.h"
#include "servo.h"
#include "dcmotor.h"
#include "delta2a_lidar.h"
#include "ws_stream.h"
//#include "lidar.h"
#include "ui.h"

// ===== Константы =====

#define SERIAL_BAUD_RATE 115200
#define SERIAL_INIT_DELAY_MS 1000
#define LOOP_DELAY_MS 1

void setup() {
  Serial.begin(SERIAL_BAUD_RATE);
  delay(SERIAL_INIT_DELAY_MS);

  Serial.println("\n========================================");
  Serial.println("   ESP32-S3 Robot Controller v2.0");
  Serial.println("========================================\n");

  // Причина последнего сброса: "brownout" = просадка питания
  Serial.print("Reset reason: ");
  Serial.println(api_resetReason());

  unsigned long totalStart = millis();

  delta2a_init(); // Лидар Delta-2A: UART1 стартует первым, чтобы не терять байты потока
  ui_init();
  wifi_init();
  api_init();
  stream_init();  // Задача приёма лидара + WebSocket-стрим оборотов (:81)
  servo_init();
  dc_init();
  //lidar_init();

  Serial.println("\n✓ All systems initialized");
  Serial.print("Total initialization took ");
  Serial.print(millis() - totalStart);
  Serial.println(" ms");
  Serial.println("========================================\n");
}

void loop() {
  // delta2a_loop() переехал в задачу lidar_stream (ws_stream.cpp): приём UART
  // больше не stall-ится вместе с HTTP-обработкой в loop
  wifi_loop();
  motor_loop();
  servo_loop();
  api_loop();
  //lidar_loop();
  delay(LOOP_DELAY_MS);
}
