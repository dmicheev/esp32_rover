#include "api.h"
#include "config.h"

#include <Arduino.h>

// Явное объявление WiFi класса для ESP32 Arduino 3.x
#include <WiFi.h>
#include <WebServer.h>
#include <ArduinoJson.h>

extern WiFiClass WiFi;

#include "servo.h"
#include "dcmotor.h"
#include "delta2a_lidar.h"
#include "ws_stream.h"
#include "ui.h"
#include "rwifi.h"
#include "apiota.h"
#include "pca9685.h"

#include <esp_system.h>

// ===== Константы =====

#define API_LOG_ENABLED true

// Рулевые сервы - только каналы колёс; каналы 14/15 заняты камерой
#define SERVO_ID_MIN 0
#define SERVO_ID_MAX (NUM_DRIVE_SERVOS - 1)
#define SERVO_ANGLE_MIN 0
#define SERVO_ANGLE_MAX 180
#define CAMERA_ANGLE_MAX 180
#define PWM_MAX_VALUE 4095
#define MOTOR_SPEED_MIN -255
#define MOTOR_SPEED_MAX 255

// ===== Глобальные объекты =====

WebServer server(HTTP_PORT);

// ===== Логирование =====

static void api_log(const String& message) {
  if (API_LOG_ENABLED) {
    Serial.println("[API] " + message);
  }
}

// ===== HTTP-ответы =====

static void applyCorsHeaders() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
  // Явно закрываем соединение после ответа: клиент закрывается первым, и у ESP32
  // не копятся серверные TIME_WAIT (пул lwIP всего 16 PCB, TCP_MSL=60с).
  // Без этого частые запросы (поллинг радара) исчерпывают пул и соединения
  // stalled-ятся на TCP-ретрансмиссиях по 2-6 секунд.
  server.sendHeader("Connection", "close");
}

static void sendJSONResponse(int code, const String& json) {
  api_log("Response [" + String(code) + "]: " + json);
  applyCorsHeaders();
  server.send(code, "application/json", json);
}

// Отправка заполненного JSON-документа со статусом 200
static void sendJsonDoc(JsonDocument& doc) {
  String json;
  serializeJson(doc, json);
  sendJSONResponse(200, json);
}

static void sendError(int code, const String& error) {
  JsonDocument doc;
  doc["error"] = error;
  String json;
  serializeJson(doc, json);
  sendJSONResponse(code, json);
}

// ===== Парсинг запросов =====

// Чтение и разбор JSON тела POST-запроса
static bool readJsonBody(JsonDocument& doc) {
  if (!server.hasArg("plain")) {
    sendError(400, "No data provided");
    return false;
  }

  api_log("Request body: " + server.arg("plain"));

  DeserializationError error = deserializeJson(doc, server.arg("plain"));
  if (error) {
    api_log("ERROR: Invalid JSON - " + String(error.c_str()));
    sendError(400, "Invalid JSON");
    return false;
  }

  return true;
}

// ===== Обработчики REST API =====

// Причина последнего сброса: brownout = просадка питания, panic/wdt = софтверная проблема
String api_resetReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_BROWNOUT:  return "brownout";
    case ESP_RST_POWERON:   return "poweron";
    case ESP_RST_SW:        return "software";
    case ESP_RST_PANIC:     return "panic";
    case ESP_RST_TASK_WDT:  return "task_wdt";
    case ESP_RST_INT_WDT:   return "int_wdt";
    case ESP_RST_WDT:       return "wdt";
    case ESP_RST_DEEPSLEEP: return "deepsleep";
    default:                return "unknown";
  }
}

void handleStatus() {
  api_log("GET /api/status");

  JsonDocument doc;
  doc["status"] = "ok";
  doc["ip"] = WiFi.localIP();
  doc["servos_count"] = NUM_DRIVE_SERVOS;
  // Диагностика: питание/WiFi. brownout в reset_reason = просадка питания
  doc["wifi_connected"] = wifi_isConnected();
  doc["rssi"] = wifi_getRSSI();
  doc["uptime_ms"] = millis();
  doc["free_heap"] = ESP.getFreeHeap();
  doc["reset_reason"] = api_resetReason();
  // Диагностика I2C: сервы создают шум на шине, тут видно её состояние
  doc["i2c_error_count"] = pca_getI2cErrorCount();
  doc["i2c_recoveries"] = pca_getI2cRecoveries();
  doc["i2c_max_write_us"] = pca_getI2cMaxWriteUs();
  // Диагностика лидара Delta-2A
  doc["lidar_ready"] = delta2a_isReady();
  doc["lidar_rps"] = delta2a_getSpeedRps();
  doc["lidar_bytes"] = delta2a_getByteCount();
  doc["lidar_revolutions"] = delta2a_getRevolutionCount();
  // Диагностика WebSocket-стрима лидара (:81)
  doc["ws_clients"] = stream_clientCount();
  doc["ws_sent"] = stream_sentCount();

  sendJsonDoc(doc);
}

void handleGetServos() {
  api_log("GET /api/servo");

  JsonDocument doc;
  JsonArray servos = doc["servos"].to<JsonArray>();

  for (int i = 0; i < NUM_DRIVE_SERVOS; i++) {
    JsonObject servo = servos.add<JsonObject>();
    servo["id"] = i;
    servo["angle"] = servo_getAngle(i);
  }

  sendJsonDoc(doc);
}

void handleSetServo() {
  api_log("POST /api/servo");

  JsonDocument doc;
  if (!readJsonBody(doc)) return;

  int id = doc["id"] | -1;
  int angle = doc["angle"] | -1;

  api_log("Servo ID: " + String(id) + ", Angle: " + String(angle));

  if (id < SERVO_ID_MIN || id > SERVO_ID_MAX) {
    sendError(400, "Invalid servo ID (must be " + String(SERVO_ID_MIN) + "-" + String(SERVO_ID_MAX) + ")");
    return;
  }

  if (angle < SERVO_ANGLE_MIN || angle > SERVO_ANGLE_MAX) {
    sendError(400, "Invalid angle (must be 0-180)");
    return;
  }

  servo_setAngle(id, angle);

  // Возвращаем фактический угол: ход рулевых зажимается до 20-160
  uint16_t actualAngle = servo_getAngle(id);
  if (actualAngle != angle) {
    api_log("Servo " + String(id) + ": angle clamped to " + String(actualAngle) + " (hardware range 20-160)");
  }

  JsonDocument response;
  response["success"] = true;
  response["servo"] = id;
  response["angle"] = actualAngle;

  sendJsonDoc(response);
}

// ===== API для управления камерой =====

void handleGetCamera() {
  api_log("GET /api/camera");

  uint16_t panAngle, tiltAngle;
  camera_getAngle(&panAngle, &tiltAngle);

  JsonDocument doc;
  doc["pan_angle"] = panAngle;
  doc["tilt_angle"] = tiltAngle;

  sendJsonDoc(doc);
}

void handleSetCameraAngle() {
  api_log("POST /api/camera/angle");

  JsonDocument doc;
  if (!readJsonBody(doc)) return;

  int panAngle = doc["pan_angle"] | 90;
  int tiltAngle = doc["tilt_angle"] | 90;

  if (panAngle < 0 || panAngle > CAMERA_ANGLE_MAX || tiltAngle < 0 || tiltAngle > CAMERA_ANGLE_MAX) {
    sendError(400, "Invalid angle (must be 0-180)");
    return;
  }

  camera_setAngle(panAngle, tiltAngle);
  api_log("Camera set: PAN=" + String(panAngle) + ", TILT=" + String(tiltAngle));

  JsonDocument response;
  response["success"] = true;
  response["pan_angle"] = panAngle;
  response["tilt_angle"] = tiltAngle;

  sendJsonDoc(response);
}

// Для обратной совместимости - PWM endpoint
void handleGetCameraPWM() {
  api_log("GET /api/camera/pwm");

  uint16_t panPWM, tiltPWM;
  camera_getPWM(&panPWM, &tiltPWM);

  JsonDocument doc;
  doc["pan_pwm"] = panPWM;
  doc["tilt_pwm"] = tiltPWM;

  sendJsonDoc(doc);
}

void handleSetCameraPWM() {
  api_log("POST /api/camera/pwm");

  JsonDocument doc;
  if (!readJsonBody(doc)) return;

  int panPWM = doc["pan_pwm"] | 1435;
  int tiltPWM = doc["tilt_pwm"] | 1435;

  if (panPWM < 0 || panPWM > PWM_MAX_VALUE || tiltPWM < 0 || tiltPWM > PWM_MAX_VALUE) {
    sendError(400, "Invalid PWM values (must be 0-4095)");
    return;
  }

  camera_setPWM(panPWM, tiltPWM);
  api_log("Camera PWM set: PAN=" + String(panPWM) + ", TILT=" + String(tiltPWM));

  JsonDocument response;
  response["success"] = true;
  response["pan_pwm"] = panPWM;
  response["tilt_pwm"] = tiltPWM;

  sendJsonDoc(response);
}

// ===== API для управления моторами =====

void handleGetMotors() {
  api_log("GET /api/motor");

  JsonDocument doc;
  doc["motorA"] = motor_getSpeedA();
  doc["motorB"] = motor_getSpeedB();
  doc["motorC"] = motor_getSpeedC();
  doc["motorD"] = motor_getSpeedD();

  sendJsonDoc(doc);
}

void handleSetMotor() {
  api_log("POST /api/motor");

  JsonDocument doc;
  if (!readJsonBody(doc)) return;

  // Частичная команда: отсутствующие поля НЕ трогаем - мотор продолжает крутиться
  // с текущей скоростью. Сначала валидируем все указанные поля, потом применяем -
  // чтобы не было частичного состояния при ошибке валидации.
  const char* motorNames[MOTOR_COUNT] = {"motorA", "motorB", "motorC", "motorD"};
  int requestedSpeeds[MOTOR_COUNT] = {
    motor_getSpeedA(), motor_getSpeedB(), motor_getSpeedC(), motor_getSpeedD()
  };

  for (int i = 0; i < MOTOR_COUNT; i++) {
    if (doc[motorNames[i]].is<int>()) {
      requestedSpeeds[i] = doc[motorNames[i]];

      if (requestedSpeeds[i] < MOTOR_SPEED_MIN || requestedSpeeds[i] > MOTOR_SPEED_MAX) {
        api_log("ERROR: Invalid " + String(motorNames[i]) + " speed: " + String(requestedSpeeds[i]));
        sendError(400, "Invalid " + String(motorNames[i]) + " speed (must be -255 to 255)");
        return;
      }
      api_log("Motor " + String(motorNames[i]) + " speed: " + String(requestedSpeeds[i]));
    }
  }

  motor_setSpeedA(requestedSpeeds[0]);
  motor_setSpeedB(requestedSpeeds[1]);
  motor_setSpeedC(requestedSpeeds[2]);
  motor_setSpeedD(requestedSpeeds[3]);

  JsonDocument response;
  response["success"] = true;
  response["motorA"] = motor_getSpeedA();
  response["motorB"] = motor_getSpeedB();
  response["motorC"] = motor_getSpeedC();
  response["motorD"] = motor_getSpeedD();

  sendJsonDoc(response);
}

void handleStopMotors() {
  api_log("POST /api/motor/stop");

  motor_stopAll();
  api_log("All motors stopped");

  JsonDocument response;
  response["success"] = true;
  response["message"] = "All motors stopped";

  sendJsonDoc(response);
}

// ===== API лидара Delta-2A =====

// GET /api/lidar?limit=N - последний завершённый оборот.
// limit - предел точек в ответе (даунсемплинг на ESP32, 16-800, по умолчанию 720).
// Обороты приходят с частотой вращения лидара (~5-10/с), опрашивать чаще нет смысла.
void handleGetLidar() {
  const int requestedLimit = server.hasArg("limit") ? server.arg("limit").toInt() : 720;
  int limit = requestedLimit;
  if (limit < 16)  limit = 16;
  if (limit > 800) limit = 800;
  if (limit != requestedLimit) {
    api_log("GET /api/lidar: limit " + String(requestedLimit) + " clamped to " + String(limit));
  }

  if (!delta2a_isReady()) {
    // Линия молчит или первый оборот ещё не собран - отдаём только статистику
    JsonDocument doc;
    doc["ready"] = false;
    doc["bytes_uart"] = delta2a_getByteCount();
    doc["frames_ok"] = 0;
    doc["rx_pin"] = delta2a_getRxPin();
    doc["baud"] = delta2a_getBaud();
    sendJsonDoc(doc);
    return;
  }

  String json;
  if (!delta2a_buildScanJson(json, (size_t)limit)) {
    sendError(503, "No lidar scan available yet");
    return;
  }

  // Точка облака большая (~10-16 КБ), без лога тела ответа
  applyCorsHeaders();
  server.send(200, "application/json", json);
}

// ===== Маршруты UI =====

void handleRoot() {
  api_log("GET / (HTML page)");
  ui_serveIndex(server);
}

void handleJoystickJS() {
  ui_serveStaticFile(server, "/joystick.js", "application/javascript");
}

void handleStyleCSS() {
  ui_serveStaticFile(server, "/style.css", "text/css");
}

void handleMainJS() {
  ui_serveStaticFile(server, "/main.js", "application/javascript");
}

void handleOptions() {
  api_log("OPTIONS (CORS preflight)");
  applyCorsHeaders();
  server.send(204);
}

void handleNotFound() {
  String message = "Not Found: " + String(server.method()) + " " + server.uri();
  api_log(message);

  if (server.uri().startsWith("/api/")) {
    sendError(404, "Endpoint not found");
  } else {
    server.send(404, "text/plain", "404 Not Found");
  }
}

// ===== Инициализация =====

void api_init() {
  Serial.println("\n=== API Initialization ===");

  // Маршруты UI
  server.on("/", HTTP_GET, handleRoot);
  server.on("/joystick.js", HTTP_GET, handleJoystickJS);
  server.on("/style.css", HTTP_GET, handleStyleCSS);
  server.on("/main.js", HTTP_GET, handleMainJS);

  // OTA маршруты
  apiota_init(server);

  // Маршруты API
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/servo", HTTP_GET, handleGetServos);
  server.on("/api/servo", HTTP_POST, handleSetServo);

  // Маршруты для управления камерой
  server.on("/api/camera", HTTP_GET, handleGetCamera);
  server.on("/api/camera/angle", HTTP_POST, handleSetCameraAngle);
  server.on("/api/camera/pwm", HTTP_GET, handleGetCameraPWM);
  server.on("/api/camera/pwm", HTTP_POST, handleSetCameraPWM);

  // Маршруты для управления моторами
  server.on("/api/motor", HTTP_GET, handleGetMotors);
  server.on("/api/motor", HTTP_POST, handleSetMotor);
  server.on("/api/motor/stop", HTTP_POST, handleStopMotors);

  // Лидар Delta-2A
  server.on("/api/lidar", HTTP_GET, handleGetLidar);

  // Обработчик неизвестных маршрутов
  server.onNotFound(handleNotFound);

  server.begin();
  Serial.println("HTTP server started on port " + String(HTTP_PORT));
}

void api_loop() {
  server.handleClient();
}
