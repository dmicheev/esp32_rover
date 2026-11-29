# Документация проекта: ESP32-S3 Robot Controller

## 📋 Обзор проекта

Прошивка робота-ровера на базе **ESP32-S3**, обеспечивающая:

- 🛞 **4 независимых колеса**: каждое колесо поворачивается своим сервоприводом (руль) и крутится своим DC-мотором (привод)
- 📡 WiFi управление через REST API и встроенный веб-интерфейс (LittleFS)
- 🕹️ Виртуальный джойстик с 3 режимами (Езда, Серво, Микс)
- 📷 Управление Pan/Tilt-камерой (серво на каналах PCA9685 14/15)
- 🔄 OTA-обновления прошивки через WiFi
- 📏 Датчик дистанции VL53L0X через мультиплексор TCA9548A (сейчас отключён в `main.cpp`)

Основная панель управления живёт в отдельном проекте `../NextUI` (Next.js). Встроенный UI в `data/` — автономный fallback.

## 📸 Фото

<table>
  <tr>
    <td><img src="pic/1.jpg" width="420" alt="Сборка шасси: 4 колеса, рулевые серво"/><br><sub>Сборка шасси: 4 колеса, рулевые серво по углам</sub></td>
    <td><img src="pic/2.jpg" width="420" alt="Монтаж электроники: драйверы моторов, проводка"/><br><sub>Монтаж электроники: драйверы моторов, силовая проводка</sub></td>
  </tr>
  <tr>
    <td><img src="pic/3.jpg" width="420" alt="ESP32-S3 и АКБ 18650, прошивка через PlatformIO"/><br><sub>Электроника в сборе: ESP32-S3, АКБ 18650, прошивка через PlatformIO</sub></td>
    <td><img src="pic/4.jpg" width="420" alt="Кот осматривает робота"/><br><sub>Приёмка инспектором 😺</sub></td>
  </tr>
  <tr>
    <td><img src="pic/5.jpg" width="420" alt="Камера ESP32-CAM на борту"/><br><sub>Камера ESP32-CAM — MJPEG-стрим с отдельного устройства</sub></td>
    <td><img src="pic/6.jpg" width="420" alt="Лидар Delta-2A на роботе"/><br><sub>Лидар Delta-2A на борту (~5–10 об/с)</sub></td>
  </tr>
  <tr>
    <td><img src="pic/7.jpg" width="420" alt="Вид сверху: лидар и электроника"/><br><sub>Вид сверху: лидар, ESP32-S3 на клеммной плате</sub></td>
    <td></td>
  </tr>
</table>

---

## 🏗️ Архитектура проекта

```
esp32_S3/
├── src/
│   ├── main.cpp          # Точка входа, инициализация системы
│   ├── pins.h            # Конфигурация GPIO пинов
│   ├── rwifi.h/cpp       # WiFi подключение (назван rwifi, чтобы не путаться с WiFi.h)
│   ├── api.h/cpp         # REST API сервер (WebServer, порт 8080)
│   ├── ui.h/cpp          # Раздача статики из LittleFS
│   ├── servo.h/cpp       # Сервоприводы через PCA9685 (+ камера Pan/Tilt)
│   ├── dcmotor.h/cpp     # Управление DC-моторами
│   ├── apiota.h/cpp      # OTA обновления прошивки
│   └── lidar.h/cpp       # VL53L0X через TCA9548A (отключён в main.cpp)
├── include/
│   ├── config.h          # Секреты и настройки (НЕ коммитится)
│   └── config.h.example  # Шаблон config.h
├── data/                 # Файлы LittleFS (встроенный UI)
│   ├── index.html, main.js, style.css, joystick.js
│   └── ota.html          # Страница OTA
├── platformio.ini        # Конфигурация PlatformIO
└── README.md
```

Порядок инициализации в `setup()`: `ui_init()` → `wifi_init()` → `api_init()` → `servo_init()` → `dc_init()`. В `loop()`: `wifi_loop()`, `api_loop()`, `delay(1)`.

---

## 🔌 Аппаратная часть

### Микроконтроллер
- **Плата:** `4d_systems_esp32s3_gen4_r8n16` (см. `platformio.ini`)
- **Платформа:** espressif32@6.13.0, фреймворк Arduino
- **Монитор:** 115200 бод

### Механика: 4 колеса = серво (руль) + мотор (привод)

| Колесо | Серво (канал PCA9685) | Мотор | Пины (IA=вперёд, IB=назад) | Сторона |
|--------|----------------------|-------|----------------------------|---------|
| B | 0 | B | 12 / 11 | левое |
| A | 1 | A | 14 / 13 | правое |
| D | 2 | D | 16 / 15 | правое |
| C | 3 | C | 18 / 17 | левое |

- Танковая схема (режим drive): левые моторы = B, C; правые = A, D.
- Скорость моторов: −255...255 (аналоговый ШИМ, пара пинов IA/IB).

### Сервоприводы и камера (PCA9685)
| Параметр | Значение |
|----------|----------|
| I2C | SDA=8, SCL=9 (Wire) |
| Адрес | 0x40 |
| Частота PWM | 50 Гц, разрешение 12 бит |
| Серво рулей | каналы 0–3 |
| Камера Pan | канал 14 |
| Камера Tilt | канал 15 |
| Модель | SG92R: PWM 140–480 |

⚠️ `servo_setAngle()` программно зажимает угол в **20–160°** (защита механики), хотя API принимает 0–180°.

### Лидар Delta-2A (включён)
Сканирующий лидар на **UART1 RX = GPIO47** (`src/pins.h`), 115200 8N1, симплекс.
Модуль `src/delta2a_lidar.cpp/h` собирает полный оборот (~5–10 об/с) и отдаёт его через
`GET /api/lidar?limit=N`. В `/api/status` есть диагностика (`lidar_ready`, `lidar_rps`,
`lidar_bytes`, `lidar_revolutions`). Визуализация — вкладка «📡 Лидар» в NextUI.
Подробности (проводка, протокол, диагностика): [DELTA2A_LIDAR.md](DELTA2A_LIDAR.md).

### Лидар VL53L0X (отключён, легаси)
VL53L0X через мультиплексор **TCA9548A** (0x70, канал 0) на `Wire1` (те же пины 8/9).
Опрос раз в 100 мс, вывод в Serial. Модуль `lidar.cpp/h` остался в проекте; для
включения раскомментируйте `lidar_init()`/`lidar_loop()` в `main.cpp` (одновременно с
Delta-2A включать смысла нет: разное назначение — точечный дальномер vs сканер).

### Используемые библиотеки
- Adafruit PWM Servo Driver Library ^3.0.2 (PCA9685)
- ArduinoJson ^7.0.4
- Adafruit_VL53L0X ^1.2.5

---

## ⚙️ Конфигурация

Секреты и настройки — в `include/config.h` (не попадает в git). Шаблон:

```bash
cp include/config.h.example include/config.h
```

| Параметр | Назначение |
|----------|------------|
| `WIFI_SSID`, `WIFI_PASSWORD` | Подключение к существующей сети (STA) |
| `SERVO_CORRECTION` | Коррекция углов серво 0–3, по умолчанию `{-5, -13, -8, -20}` |
| `HTTP_PORT` | Порт HTTP сервера (8080) |

Подробности: [CONFIG_SETUP.md](CONFIG_SETUP.md).

---

## 📖 Описание модулей

### `main.cpp`
Точка входа: Serial 115200, последовательная инициализация всех подсистем, замер времени инициализации.

### `pins.h`
Все GPIO: I2C (8/9) и пары пинов моторов A–D (см. таблицу выше).

### `servo.h/cpp`
- `servo_init()` — I2C, PCA9685, 50 Гц, серво 0–3 в 90°, камера в 90/90
- `servo_setAngle(servoNum, angle)` — угол + коррекция `correction[]`, зажим 20–160°, перевод в PWM
- `servo_getAngle(servoNum)`
- Камера: `camera_setAngle/getAngle` (градусы 0–180), `camera_setPWM/getPWM` (PWM 140–480)

### `dcmotor.h/cpp`
- `dc_init()` — пины в OUTPUT, стоп всех
- `motor_setSpeedA/B/C/D(speed)` — −255...255 (+ вперёд, − назад)
- `motor_getSpeedA/B/C/D()`, `motor_stopAll()`

### `rwifi.h/cpp`
Подключение к WiFi (STA), таймаут 10 с. При неудаче робот продолжает работать без сети. ⚠️ `wifi_getIP()` возвращает `softAPIP()` — реальный IP смотрите в логе `wifi_init` или в `GET /api/status`.

### `api.h/cpp`
WebServer на порту 8080, CORS `*`, логи с префиксом `[API]`. JSON тела POST читаются из `server.arg("plain")` и валидируются (серво id 0–15, угол 0–180, PWM 0–4095, скорость −255..255).

### `ui.h/cpp`
LittleFS и раздача статики без кэширования: `ui_serveIndex()`, `ui_serveStaticFile()`, `ui_fileExists()`. При отсутствии `/index.html` — предупреждение в лог.

### `apiota.h/cpp`
OTA-обновление: страница `/api/ota` (`ota.html` из LittleFS), загрузка `.bin` POST-ом на `/api/ota/upload` (multipart), лимит 6.25 МБ, после успешной прошивки — перезагрузка. Логи `[OTA]`.

### `lidar.h/cpp`
VL53L0X через TCA9548A (канал 0), `lidar_init()` / `lidar_loop()`. **Сейчас отключён в `main.cpp`.**

---

## 📡 REST API

| Метод | Эндпоинт | Описание |
|-------|----------|----------|
| GET | `/api/status` | Статус: `{status, ip, servos_count}` |
| GET | `/api/servo` | Углы серво 0–3 |
| POST | `/api/servo` | `{id:0..15, angle:0..180}` |
| GET | `/api/camera` | `{pan_angle, tilt_angle}` |
| POST | `/api/camera/angle` | `{pan_angle, tilt_angle}` (0–180) |
| GET/POST | `/api/camera/pwm` | `{pan_pwm, tilt_pwm}` (0–4095) — легаси |
| GET | `/api/motor` | `{motorA, motorB, motorC, motorD}` |
| POST | `/api/motor` | `{motorA?, motorB?, motorC?, motorD?}` — можно частично |
| POST | `/api/motor/stop` | Останов всех моторов |
| GET | `/` , `/joystick.js`, `/style.css`, `/main.js` | Встроенный UI (LittleFS) |
| GET | `/api/ota` | Страница OTA |
| POST | `/api/ota/upload` | Загрузка прошивки (.bin) |

### Примеры

```bash
curl -X POST http://<IP>:8080/api/servo \
  -H "Content-Type: application/json" \
  -d '{"id":0,"angle":45}'

curl -X POST http://<IP>:8080/api/motor \
  -H "Content-Type: application/json" \
  -d '{"motorA":100,"motorB":100,"motorC":100,"motorD":100}'

curl -X POST http://<IP>:8080/api/motor/stop

curl -X POST http://<IP>:8080/api/camera/angle \
  -H "Content-Type: application/json" \
  -d '{"pan_angle":90,"tilt_angle":90}'
```

---

## 🕹️ Джойстик (встроенный UI) — 3 режима

Механика: 4 колеса, каждое с серво-рулём и мотором.

1. **🚗 Езда (drive)** — только моторы, танковое управление:
   - Y — газ/назад, X — дифференциальный поворот
   - Левые моторы B, C: `(y−x)/100·255`; правые A, D: `(y+x)/100·255`
2. **🔧 Серво (servo)** — только руление колёсами:
   - X: `targetAngle = 90 − x`; серво0 = серво1 = targetAngle, серво2 = серво3 = 180 − targetAngle (зеркальные пары)
   - Y игнорируется, моторы не трогаются
3. **🎯 Микс (mixed)** — руление как в servo (ось X) + все 4 мотора одной скоростью `y·255/100` (ось Y); поворот только рулями

Актуальная реализация алгоритмов — в NextUI (`../NextUI/lib/joystick-algorithms.ts`), дубль в `data/joystick.js`.

---

## 🔧 Сборка и загрузка

Требования: PlatformIO, Python **3.10–3.13** (3.14 не поддерживается).

```bash
pio run                 # сборка
pio run -t upload       # прошивка
pio run -t uploadfs     # файлы data/ → LittleFS (обязательно при первом прошивании!)
pio device monitor      # монитор порта, 115200
```

**platformio.ini (актуально):**

```ini
[env:esp32-s3-devkitc1-n16r8]
platform = espressif32@6.13.0
board = 4d_systems_esp32s3_gen4_r8n16
framework = arduino
monitor_speed = 115200
lib_deps =
    adafruit/Adafruit PWM Servo Driver Library@^3.0.2
    bblanchon/ArduinoJson@^7.0.4
    adafruit/Adafruit_VL53L0X@^1.2.5
board_build.filesystem = littlefs
board_build.esp32_arduino2_lib_include = true
```

---

## 🐛 Отладка

**Префиксы логов в Serial (115200):**
- `[API]` — запросы REST API
- `[OTA]` — OTA-обновление
- `[UI]` — раздача статики

| Проблема | Решение |
|----------|---------|
| PCA9685 не найден | Проверьте I2C (SDA 8, SCL 9) и адрес 0x40 |
| Серво дрожит | Отдельное питание 5V для PCA9685 |
| Углы «не доходят» | Коррекция `SERVO_CORRECTION` в config.h; зажим 20–160° в servo.cpp |
| Пустая страница по HTTP | Не загружен LittleFS → `pio run -t uploadfs` |
| Нет ответа в Serial | Скорость 115200 |
| Python 3.14 ошибка | Ставьте Python 3.10–3.13 |

---

## 📚 Дополнительная документация

- [CONFIG_SETUP.md](CONFIG_SETUP.md) — настройка config.h
- [MOTOR_CONTROL.md](MOTOR_CONTROL.md) — управление моторами в UI
- [API_LOGGING.md](API_LOGGING.md) — логирование API
- [LITTLEFS_CONFIG.md](LITTLEFS_CONFIG.md) — работа с LittleFS
- [IMPLEMENTATION.md](IMPLEMENTATION.md) — история реализации WiFi-модуля (почему `rwifi`)
- `../NextUI/` — основная веб-панель (Next.js), `../AGENTS.md` — шпаргалка по проекту

---

**Версия документации:** 3.0
**Дата обновления:** Ноябрь 2026
**Изменения:** актуализирована под текущий код — плата 4d_systems Gen4 R8N16, механика 4 колеса (серво-руль + мотор на каждое), добавлены камера (каналы 14/15), лидар VL53L0X/TCA9548A, актуальные эндпоинты, удалены неактуальные разделы (Serial CLI, AP-режим, servo_setLimits).
