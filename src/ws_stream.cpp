// WebSocket-стрим оборотов лидара Delta-2A и задача приёма UART-потока.
// Общая схема и обоснование - ws_stream.h. Протокол простого push-канала:
//   сервер -> клиент: JSON оборота, тот же формат, что GET /api/lidar
//   клиент -> сервер: {"limit":N} - плотность точек (общая для всех клиентов)
//
// Перенос из старого проекта esp32_S3_lidar (там WebSocketsServer :81 работал
// с этим же лидаром на ~30 КБ/с). Клиент: LidarTab NextUI (ws://<ip>:81).

#include "ws_stream.h"
#include "config.h"

#include <Arduino.h>
#include <WebSocketsServer.h>
#include <ArduinoJson.h>

#include "delta2a_lidar.h"

// ===== Конфигурация =====

static const size_t WS_POINTS_DEFAULT = 360;  // стартовая плотность (клиент меняет {"limit":N})

// Задача приёма: ядро 1 (как loop; ядро 0 занято WiFi/lwIP), приоритет 2 -
// выше loopTask(1): UART-поток важнее отрисовки HTTP-ответов.
static const uint32_t    TASK_STACK_SIZE  = 8192;
static const UBaseType_t TASK_PRIORITY    = 2;
static const BaseType_t  TASK_CORE        = 1;

// ===== Состояние =====

static WebSocketsServer s_ws(WS_STREAM_PORT);
static char s_tx[DELTA2A_SCAN_JSON_MAX];       // буфер рассылки (только задача стрима)

static volatile size_t   s_limit   = WS_POINTS_DEFAULT;  // пишется в wsEvent (задача стрима)
static volatile uint32_t s_clients = 0;                  // пишется задачей, читает /api/status
static volatile uint32_t s_sent    = 0;

// ===== Рассылка =====

static void broadcastScan() {
  if (s_clients == 0) return;
  const size_t len = delta2a_formatScanJson(s_tx, sizeof(s_tx), s_limit);
  if (len > 0) {
    s_ws.broadcastTXT((const uint8_t *)s_tx, len);
    s_sent++;
  }
}

// ===== События WebSocket =====

static void wsEvent(uint8_t num, WStype_t type, uint8_t *payload, size_t length) {
  switch (type) {
    case WStype_CONNECTED: {
      Serial.printf("[WS] Клиент #%u подключился с %s\n",
                    (unsigned)num, s_ws.remoteIP(num).toString().c_str());
      // Текущий оборот сразу, не дожидаясь границы оборота (~130 мс)
      const size_t len = delta2a_formatScanJson(s_tx, sizeof(s_tx), s_limit);
      if (len > 0) s_ws.sendTXT(num, (const uint8_t *)s_tx, len);
      break;
    }
    case WStype_DISCONNECTED:
      Serial.printf("[WS] Клиент #%u отключился\n", (unsigned)num);
      break;
    case WStype_TEXT: {
      // {"limit":N} - плотность точек (общая на всех клиентов; обычно вкладка одна)
      char text[64] = {0};
      const size_t n = (length < sizeof(text) - 1) ? length : sizeof(text) - 1;
      memcpy(text, payload, n);
      JsonDocument doc;
      if (deserializeJson(doc, text) == DeserializationError::Ok) {
        long l = doc["limit"] | -1L;
        if (l >= 16 && l <= 800) {
          s_limit = (size_t)l;
          Serial.printf("[WS] limit=%u\n", (unsigned)s_limit);
        }
      }
      break;
    }
    default:
      break;   // bin/error/fragment - не используем
  }
}

// ===== Задача стрима =====

// Приём UART + обслуживание WS + рассылка оборотов. Всё в одной задаче:
// и delta2a_loop(), и ws.loop(), и broadcastTXT вызываются только отсюда,
// гонок между ними нет.
static void streamTask(void *) {
  for (;;) {
    delta2a_loop();                       // приём UART, разбор кадров, публикация оборотов
    s_ws.loop();                          // рукопожатия, ping/pong, кадры клиентов
    if (delta2a_hasNewRevolution()) broadcastScan();
    s_clients = s_ws.connectedClients();
    vTaskDelay(pdMS_TO_TICKS(1));         // 1 мс, как LOOP_DELAY_MS; буфер UART 4096 байт
  }
}

// ===== Публичный интерфейс =====

void stream_init() {
  Serial.printf("\n=== Lidar Stream Initialization (WebSocket :%u) ===\n",
                (unsigned)WS_STREAM_PORT);

  s_ws.onEvent(wsEvent);
  // Отсекаем зависших клиентов: ping каждые 10 с, ответ ждём 3 с, 2 промаха = disconnect
  s_ws.enableHeartbeat(10000, 3000, 2);
  s_ws.begin();

  if (xTaskCreatePinnedToCore(streamTask, "lidar_stream", TASK_STACK_SIZE, nullptr,
                              TASK_PRIORITY, nullptr, TASK_CORE) != pdPASS) {
    Serial.println("[WS] ОШИБКА: не удалось создать задачу стрима!");
    return;
  }

  Serial.printf("WebSocket server started on port %u, task on core %d\n",
                (unsigned)WS_STREAM_PORT, (int)TASK_CORE);
  Serial.println("===========================\n");
}

uint32_t stream_clientCount() { return s_clients; }
uint32_t stream_sentCount()   { return s_sent; }
