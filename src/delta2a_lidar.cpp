// Лидар Delta-2A: приём и декодирование протокола (перенос из esp32_S3_lidar/src/main.cpp).
// UART 8N1, TTL 3,3 В, симплекс (лидар только передаёт). TX лидара -> LIDAR_UART_RX.
// Проводка: VCC -> +5 В (пуск ~600 мА), M+/M- -> 3,3 В (двигатель), GND общий.
//
// Формат кадра: AA LL LL VV 61 CC PP PP <payload> CK CK (big-endian).
// 0xAD = измерения (скорость + стартовый угол + N троек "сигнал + расстояние"),
// 0xAE = скорость/ошибка вращения. Оборот = 16 секторов по 22,5°; граница оборота -
// стартовый угол нового кадра меньше предыдущего (сворот 360° -> 0°).

#include "delta2a_lidar.h"
#include "pins.h"

#include <limits.h> // ULONG_MAX

// ===== Конфигурация =====

// Фактическая скорость ЭТОГО экземпляра; паспорт Delta-2A - 230400.
// Признак несовпадения: байты идут, кадры=0 и счётчики ошибок не растут.
static const uint32_t LIDAR_BAUD = 115200;

static const uint32_t STATS_PERIOD_MS = 1000; // период вывода статистики в Serial
static const size_t   RX_BUFFER_SIZE  = 4096; // дефолтных 256 байт мало (~22 мс потока)
static const uint32_t NO_DATA_WARN_MS = 10000;

// ===== Константы протокола =====

enum : uint8_t {
  FRAME_HEADER     = 0xAA,
  FRAME_TYPE       = 0x61,
  CMD_NEW_DISTANCE = 0xAD,   // измерения: payload 3N+5
  CMD_LIDAR_SPEED  = 0xAE,   // скорость / сообщение об ошибке: payload 1
  MIN_FRAME_LEN    = 6,      // границы как в SDK
  MAX_FRAME_LEN    = 250,
};

// ===== Состояние драйвера =====

struct ScanPoint { float angle_deg; float dist_mm; };

static uint8_t  s_frame[2 + MAX_FRAME_LEN];  // кадр целиком, с контрольной суммой
static uint16_t s_have = 0;                  // принято байт в текущем кадре
static uint16_t s_need = 0;                  // полный размер кадра на линии
enum RxState : uint8_t { ST_AA, ST_LEN_MSB, ST_LEN_LSB, ST_BODY };
static RxState  s_state = ST_AA;

// Двойной буфер оборотов: активный заполняется из UART, "done" хранит последний
// завершённый оборот для сети (memcpy на границе оборота не прерывает приём)
constexpr size_t MAX_POINTS_PER_REV = 1600;   // ~769 при 5 кГц и 6,5 об/с - с запасом
static ScanPoint s_scan[MAX_POINTS_PER_REV];
static ScanPoint s_scan_done[MAX_POINTS_PER_REV];
static size_t    s_scan_count = 0;
static size_t    s_done_count = 0;
static float     s_last_start = 1.0e9f;
static uint32_t  s_done_at_ms = 0;            // millis() завершения последнего оборота

// Снимок статистики на момент завершения оборота (для стабильного ответа API)
static float s_done_min_mm = 0, s_done_max_mm = 0;

// Потокобезопасность: приём лидара живёт в задаче стрима (ws_stream.cpp), а
// done-буфер читается HTTP-обработчиком из loopTask. Публикация оборота и
// копирование читателем идут под spinlock - держим его только на memcpy точек
// (~10-40 мкс при типичных 200-800 точках), НЕ на форматирование JSON.
static portMUX_TYPE s_snapMux = portMUX_INITIALIZER_UNLOCKED;
static bool s_newRev = false;   // новый оборот готов (сигнал задаче стрима: разослать)

// Статистика
static uint32_t s_frames_ok = 0, s_cksum_err = 0, s_len_err = 0, s_unknown_cmd = 0;
static uint32_t s_bytes_uart = 0;
static uint32_t s_revolutions = 0;
static float    s_speed_rps = 0;

// ===== Контрольная сумма (алгоритм выбирается по байту версии кадра) =====

static uint16_t sum16(const uint8_t *p, size_t n) {
  uint16_t s = 0;
  while (n--) s = (uint16_t)(s + *p++);
  return s;
}

static uint16_t crc16_modbus(const uint8_t *p, size_t n) {  // = calcCheckSum из SDK
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < n; ++i) {
    crc ^= p[i];
    for (int b = 0; b < 8; ++b)
      crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0xA001) : (uint16_t)(crc >> 1);
  }
  return crc;
}

static bool verifyChecksum() {
  const uint8_t  version = s_frame[3];                                   // < 1 -> CRC16
  const uint16_t wire    = (uint16_t)((s_frame[s_need - 2] << 8) | s_frame[s_need - 1]);
  const uint16_t calc    = (version < 1) ? crc16_modbus(s_frame, s_need - 2)
                                         : sum16(s_frame, s_need - 2);
  return calc == wire;
}

// ===== Разбор команд =====

static void handleMeasure() {
  const uint16_t paramLen = (uint16_t)((s_frame[6] << 8) | s_frame[7]);
  const uint8_t *p = &s_frame[8];
  if (paramLen < 5) return;

  s_speed_rps = p[0] * 0.05f;                                   // об/с
  const float  startAngle = (float)(((uint16_t)p[3] << 8) | p[4]) * 0.01f;
  const size_t n = (paramLen - 5) / 3;
  if (n == 0) return;

  // Граница оборота: сворот стартового угла (360° -> 0°), как combineScan в SDK
  if (startAngle < s_last_start && s_scan_count > 0) {
    s_revolutions++;
    float minMm = 1.0e9f, maxMm = 0;
    for (size_t i = 0; i < s_scan_count; ++i) {
      const float d = s_scan[i].dist_mm;
      if (d < minMm) minMm = d;
      if (d > maxMm) maxMm = d;
    }
    portENTER_CRITICAL(&s_snapMux);       // публикация оборота для читателей
    memcpy(s_scan_done, s_scan, s_scan_count * sizeof(ScanPoint));
    s_done_count  = s_scan_count;
    s_done_min_mm = (s_scan_count > 0) ? minMm : 0;
    s_done_max_mm = maxMm;
    s_done_at_ms  = millis();
    portEXIT_CRITICAL(&s_snapMux);
    s_newRev = true;                      // задача стрима отправит его в WebSocket
    s_scan_count = 0;
  }
  s_last_start = startAngle;

  for (size_t i = 0; i < n && s_scan_count < MAX_POINTS_PER_REV; ++i) {
    // const uint8_t signal = p[5 + 3 * i];                       // качество сигнала
    const uint16_t raw = (uint16_t)((p[6 + 3 * i] << 8) | p[7 + 3 * i]);
    if (raw == 0) continue;                                       // нет отражения
    s_scan[s_scan_count].angle_deg = startAngle + 22.5f * (float)i / (float)n;
    s_scan[s_scan_count].dist_mm   = raw * 0.25f;                 // 0,25 мм на единицу
    s_scan_count++;
  }
}

static void handleSpeed() {
  if (s_need < 11) return;                                        // payload из 1 байта обязан быть
  const float rps = s_frame[8] * 0.05f;
  Serial.printf("[DELTA2A] 0xAE: скорость/ошибка %.2f об/с (диапазон 4-10)\n", rps);
}

static void processFrame() {
  if (s_frame[4] != FRAME_TYPE)  { s_len_err++;   return; }       // кадр мусора
  if (!verifyChecksum())         { s_cksum_err++; return; }
  s_frames_ok++;
  switch (s_frame[5]) {
    case CMD_NEW_DISTANCE: handleMeasure(); break;
    case CMD_LIDAR_SPEED:  handleSpeed();   break;                // 0xA9/0xAB не реализованы
    default:               s_unknown_cmd++; break;
  }
}

// ===== Автомат приёмника (как CLidarPacketReceiver в SDK) =====

static void feed(uint8_t b) {
  switch (s_state) {
    case ST_AA:
      if (b == FRAME_HEADER) { s_frame[0] = b; s_have = 1; s_state = ST_LEN_MSB; }
      break;
    case ST_LEN_MSB:
      if (b == 0x00)              { s_frame[1] = b; s_have = 2; s_state = ST_LEN_LSB; }
      else if (b == FRAME_HEADER) { s_frame[0] = b; s_have = 1; }   // остаёмся в заголовке
      else                        { s_state = ST_AA; }
      break;
    case ST_LEN_LSB:
      if (b < MIN_FRAME_LEN || b > MAX_FRAME_LEN) { s_len_err++; s_state = ST_AA; break; }
      s_frame[2] = b; s_have = 3;
      s_need = (uint16_t)b + 2;                                   // полный размер кадра
      s_state = ST_BODY;
      break;
    case ST_BODY:
      s_frame[s_have++] = b;
      if (s_have == s_need) { s_state = ST_AA; processFrame(); }
      break;
  }
}

// ===== Публичный интерфейс =====

void delta2a_init() {
  Serial.printf("[DELTA2A] Init: %lu 8N1, TX лидара -> GPIO%d (симплекс)\n",
                (unsigned long)LIDAR_BAUD, LIDAR_UART_RX);

  // ВАЖНО: буфер до begin(); дефолтных 256 байт хватает на ~22 мс потока
  Serial1.setRxBufferSize(RX_BUFFER_SIZE);
  // TX = -1: протокол симплексный, передатчик ESP32 физически не подключается
  Serial1.begin(LIDAR_BAUD, SERIAL_8N1, LIDAR_UART_RX, -1);
}

void delta2a_loop() {
  while (Serial1.available() > 0) {
    s_bytes_uart++;
    feed((uint8_t)Serial1.read());
  }

  // Диагностика "мёртвой" линии: ни одного байта с момента старта
  if (s_bytes_uart == 0 && millis() > 3000) {
    static uint32_t t_warn = 0;
    if (millis() - t_warn >= NO_DATA_WARN_MS) {
      t_warn = millis();
      Serial.printf("[DELTA2A] ⚠ нет ни одного байта. Проверьте: 1) крутится ли башенка "
                    "(питание M+/M- 3,3 В); 2) VCC +5 В; 3) TX лидара -> GPIO%d; 4) общий GND.",
                    LIDAR_UART_RX);
    }
  }

  // Статистика раз в секунду: норма - ошибка_cks=0, скорость 4-10 об/с
  static uint32_t t_last = 0;
  const uint32_t now = millis();
  if (now - t_last >= STATS_PERIOD_MS) {
    t_last = now;
    Serial.printf("[DELTA2A] байт=%lu оборотов=%lu точек/об=%u скорость=%.2f об/с кадры=%lu "
                  "ошибка_cks=%lu ошибка_длины=%lu неизвестных=%lu\n",
                  (unsigned long)s_bytes_uart, (unsigned long)s_revolutions,
                  (unsigned)s_done_count, s_speed_rps, (unsigned long)s_frames_ok,
                  (unsigned long)s_cksum_err, (unsigned long)s_len_err,
                  (unsigned long)s_unknown_cmd);
  }
}

bool delta2a_isReady() {
  return s_done_count > 0;
}

unsigned long delta2a_scanAgeMs() {
  return (s_done_at_ms == 0) ? ULONG_MAX : millis() - s_done_at_ms;
}

uint32_t delta2a_getByteCount()       { return s_bytes_uart; }
uint32_t delta2a_getRevolutionCount() { return s_revolutions; }
float    delta2a_getSpeedRps()        { return s_speed_rps; }
int      delta2a_getRxPin()           { return LIDAR_UART_RX; }
uint32_t delta2a_getBaud()            { return LIDAR_BAUD; }

// ===== JSON оборота (общее ядро для HTTP и WebSocket) =====

// Метаданные оборота - забираются вместе с копией точек под s_snapMux
struct SnapshotMeta {
  size_t   count;
  float    minMm;
  float    maxMm;
  uint32_t atMs;
};

// Формат полного JSON оборота в буфер: заголовок со статистикой + точки с
// даунсемплингом до maxPoints. pts обязан быть стабильным всё время
// форматирования: локальная копия (HTTP-путь) или доступ из задачи приёма (WS).
// Возвращает записанную длину; 0 = нет данных или буфер мал.
static size_t formatScanJson(char* buf, size_t bufSize, const ScanPoint* pts,
                             const SnapshotMeta& meta, size_t maxPoints) {
  if (meta.count == 0) return 0;

  // Границы и даунсемплинг: отдаём каждую N-ю точку
  if (maxPoints < 16)  maxPoints = 16;
  if (maxPoints > 800) maxPoints = 800;
  size_t step = (meta.count + maxPoints - 1) / maxPoints;
  if (step == 0) step = 1;

  // ВАЖНО: буфер должен вмещать весь заголовок (~300 байт) - иначе snprintf
  // обрежет его и JSON станет невалидным (точки прилипнут к оборванному полю)
  size_t off = (size_t)snprintf(buf, bufSize,
           "{\"ready\":true,\"rps\":%.2f,\"min_mm\":%.1f,\"max_mm\":%.1f,"
           "\"points\":%u,\"returned\":%u,\"age_ms\":%lu,"
           "\"revolutions\":%lu,\"bytes_uart\":%lu,\"frames_ok\":%lu,"
           "\"checksum_errors\":%lu,\"length_errors\":%lu,\"unknown_cmds\":%lu,"
           "\"rx_pin\":%d,\"baud\":%lu,\"pts\":[",
           s_speed_rps, meta.minMm, meta.maxMm,
           (unsigned)meta.count, (unsigned)((meta.count + step - 1) / step),
           (unsigned long)(millis() - meta.atMs),
           (unsigned long)s_revolutions, (unsigned long)s_bytes_uart,
           (unsigned long)s_frames_ok, (unsigned long)s_cksum_err,
           (unsigned long)s_len_err, (unsigned long)s_unknown_cmd,
           LIDAR_UART_RX, (unsigned long)LIDAR_BAUD);
  if (off == 0 || off >= bufSize) return 0;

  for (size_t i = 0; i < meta.count; i += step) {
    if (off + 32 > bufSize) return 0;   // точка + разделитель + "]}": не влезает
    off += (size_t)snprintf(buf + off, bufSize - off, "%s[%.2f,%.1f]",
             (i == 0) ? "" : ",", pts[i].angle_deg, pts[i].dist_mm);
  }
  buf[off++] = ']';
  buf[off++] = '}';
  buf[off]   = '\0';
  return off;
}

bool delta2a_buildScanJson(String& out, size_t maxPoints) {
  if (s_done_count == 0) return false;

  // Копия оборота под spinlock: форматирование занимает миллисекунды, держать
  // mux на нём нельзя. Буферы статические: HTTP обслуживается единственным
  // клиентом WebServer из loopTask, реентерабельности нет.
  static ScanPoint snapPts[MAX_POINTS_PER_REV];
  static char      snapJson[DELTA2A_SCAN_JSON_MAX];
  SnapshotMeta meta;
  portENTER_CRITICAL(&s_snapMux);
  meta.count = s_done_count;
  memcpy(snapPts, s_scan_done, meta.count * sizeof(ScanPoint));
  meta.minMm = s_done_min_mm;
  meta.maxMm = s_done_max_mm;
  meta.atMs  = s_done_at_ms;
  portEXIT_CRITICAL(&s_snapMux);

  const size_t len = formatScanJson(snapJson, sizeof(snapJson), snapPts, meta, maxPoints);
  if (len == 0) return false;
  out = snapJson;   // одно выделение heap на весь ответ
  return true;
}

size_t delta2a_formatScanJson(char* buf, size_t bufSize, size_t maxPoints) {
  if (s_done_count == 0) return 0;

  // ⚠ Только из задачи приёма лидара (ws_stream.cpp): задача - единственный
  // писатель done-буфера, читать его можно без копии и блокировок
  SnapshotMeta meta;
  meta.count = s_done_count;
  meta.minMm = s_done_min_mm;
  meta.maxMm = s_done_max_mm;
  meta.atMs  = s_done_at_ms;
  return formatScanJson(buf, bufSize, s_scan_done, meta, maxPoints);
}

bool delta2a_hasNewRevolution() {
  if (!s_newRev) return false;
  s_newRev = false;   // флаг одноразовый: сбрасываем при чтении
  return true;
}