# FilamentSense — ESP32 Firmware

> **Гілка `v2-idf`:** іде переписування на ESP-IDF v6.1 без Arduino. Нижче описано Arduino-версію (код у `src/`, `include/`, `platformio.ini`), яка лишається референсом до фази F6. Нова архітектура — `docs/refactor-plan.md`, рішення — `docs/adr/`, BLE v2 — `docs/shared/02_ble_contract_v2.md`. Збірка v2: розширення ESP-IDF у VS Code або `idf.py build`; host-тести — `test/host`.

## Що це
ESP32-C6 пристрій (PlatformIO + Arduino framework). Зважує котушки з філаментом (HX711), вимірює температуру/вологість/тиск всередині боксу (BME280), підключається до принтера Bambu P1S через MQTT по Wi-Fi, надає всі дані і команди Android-додатку через BLE.

## Пов'язаний проєкт
**Android-додаток**: `../AndroidStudioProjects/FilamentSenseApp/`
ESP32 — BLE peripheral (сервер), Android — BLE central (клієнт). Обидва є частиною однієї системи.

---

## Апаратура
- **MCU**: ESP32-C6-DevKitC-1
- **Ваги**: до 4× HX711 (по одному на котушку) → `ScaleManager` → `Hx711Array`
- **Навколишнє середовище**: BME280 (температура / вологість / тиск атмосферний) → `Bme280Sensor`
- **Кнопки**: `ButtonInput` (фізичні кнопки для калібрування)
- **Wi-Fi**: для MQTT-підключення до Bambu P1S

---

## Архітектура

```
src/
├── main.cpp                    # Точка входу: ініціалізація Application
├── app/
│   ├── Application             # Головний оркестратор setup()/loop()
│   ├── BambuMqttListener       # MQTT клієнт Bambu P1S (PubSubClient)
│   ├── NetworkService          # Wi-Fi + MQTT підключення/перепідключення
│   ├── StatusReport            # Telegram-сповіщення (поріг, події)
│   └── CalibrationConsole      # Серійна консоль для ручного калібрування
├── ble/
│   └── BleService              # BLE peripheral сервер (NimBLE)
├── domain/
│   └── FilamentSenseService    # Бізнес-логіка (вага, поріг, alerts)
├── hal/
│   ├── env/Bme280Sensor        # BME280 HAL
│   ├── hx711/Hx711Array        # HX711 raw драйвер
│   ├── scale/ScaleManager      # Розрахунок ваги, тари, залишку
│   └── buttons/ButtonInput     # Кнопки HAL
└── storage/
    └── FlashStore              # NVS persistent storage (ESP32 Preferences)
```

### Application — стан принтера (state machine)
`PrinterCmdState`: `kIdle` → `kHeating` → `kWaitingToReprint`
Команди від Android надходять у `QueueHandle_t ble_cmd_queue_` і обробляються в `loop()`.

---

## BLE протокол

**Service UUID**: `4fafc201-1fb5-459e-8fcc-c5c9c331914b`

| Characteristic  | UUID (suffix) | Тип             | Опис |
|-----------------|---------------|-----------------|------|
| SPOOL_DATA      | `...26a0`     | Read + Notify   | 21 байт binary (одна котушка) |
| ENV_DATA        | `...26b0`     | Read + Notify   | 12 байт binary (t/h/p) |
| CMD             | `...26b2`     | Write no-resp.  | JSON команди від Android |
| CONFIG          | `...26b3`     | Read + Write    | JSON конфіг (mqtt_host) |
| PRINTER_STATUS  | `...26b4`     | Read + Notify   | JSON телеметрія принтера |

### SPOOL_DATA — 21 байт, little-endian
```
[0..3]  float  remainingGrams
[4..7]  float  grossWeightGrams
[8..11] float  baselineWeight
[12..19] int64  baselineTimestamp (Unix секунди; 0 = не встановлено)
[20]    uint8  hasFilament (0=false)
```

### ENV_DATA — 12 байт, little-endian
```
[0..3]  float  temperatureCelsius
[4..7]  float  humidityPercent
[8..11] float  pressureHpa
```

### CMD — JSON команди Android → ESP32
```json
{"cmd":"save_baseline","slot":0}
{"cmd":"set_tare","slot":0,"value":3000.0,"nominal":3000}
{"cmd":"set_threshold","warning":500,"critical":100,"empty":10}
{"cmd":"manual_report"}
{"cmd":"heat_bed","target":61}
{"cmd":"heat_nozzle","target":220}
{"cmd":"reprint"}
{"cmd":"get_printer_status"}
{"cmd":"load_filament","target_temp":220}
{"cmd":"unload_filament"}
```
`load_filament`/`unload_filament` — заряджання/вивантаження філаменту в екструдер (без AMS, зовнішня котушка). Заблоковані, якщо `printer_cmd_state_ != kIdle` або принтер зараз друкує (`gcode_state == "RUNNING"`). `target_temp` опційний (дефолт 220°C).
`heat_nozzle` — на відміну від `heat_bed` (ступінчастий нагрів через власну state machine, щоб не термошокувати скло столу), шле єдиний прямий gcode `M104 S<target>` через `publishGcodeLine()` — соплу термошок не загрожує. `target` опційний (дефолт 220°C).

### PRINTER_STATUS — JSON (скорочені ключі для BLE MTU)
```json
{"gs":"RUNNING","f":"file.3mf","nt":"254.9","ntt":255,"bt":"65.0","btt":65,"pct":67,"rem":22,"ly":95,"tly":166,"fil":true}
```
`gs`=gcodeState · `f`=fileName · `nt`=nozzleTemp · `ntt`=nozzleTarget · `bt`=bedTemp · `btt`=bedTarget · `pct`=progress% · `rem`=remainingMinutes · `ly`=layer · `tly`=totalLayers · `fil`=filament завантажений в екструдер (з `hw_switch_state`, присутнє лише якщо принтер вже надіслав це поле)

---

## Bambu MQTT — повторний друк (project_file)

**Топік публікації**: `device/<SERIAL>/request`

```json
{
  "print": {
    "sequence_id": "1",
    "command": "project_file",
    "param": "Metadata/plate_1.gcode",
    "subtask_name": "file.3mf",
    "plate_idx": 0,
    "url": "file:///sdcard/cache/file.3mf",
    "timelapse": false,
    "bed_leveling": true,
    "flow_cali": false,
    "vibration_cali": false,
    "layer_inspect": false,
    "use_ams": false,
    "ams_mapping": [-1]
  }
}
```

**Критично**: `ams_mapping` **не може бути** `[]` — принтер мовчки ігнорує команду.
Без AMS: `"ams_mapping": [-1]`. Реалізація: `BambuMqttListener::publishReprintFile()`.

---

## Bambu MQTT — завантаження/вивантаження філаменту (без AMS)

Реверс-інжинірена спільнотою команда `ams_change_filament` (не задокументована офіційно Bambu Lab; **не перевірена на реальному принтері** — тестувати обережно). Без AMS `ams_id=255`/`slot_id` адресують зовнішню котушку; `target=254` = завантажити із зовнішньої котушки, `target=255` = вивантажити.

**Завантажити** (`BambuMqttListener::publishLoadFilament()`):
```json
{"print":{"sequence_id":"0","command":"ams_change_filament","ams_id":255,"slot_id":0,"target":254,"curr_temp":230,"tar_temp":220}}
```

**Вивантажити** (`BambuMqttListener::publishUnloadFilament()`):
```json
{"print":{"sequence_id":"0","command":"ams_change_filament","ams_id":255,"slot_id":255,"target":255,"curr_temp":0,"tar_temp":0}}
```

`curr_temp` при завантаженні береться з поточної `nozzle_temper` (0, якщо телеметрія ще невідома); `tar_temp` — бажана температура екструзії (з BLE-команди `target_temp`, дефолт 220°C).

### Датчик філаменту в екструдері

Поле `hw_switch_state` у `push_status` (0/1 для P1S без AMS) — апаратний датчик наявності філаменту в екструдері (не в AMS-лотку). Кешується в `BambuTelemetry.hw_switch_state` (`-1` = ще не отримано) і публікується в BLE `PRINTER_STATUS` як `"fil"` (boolean).

**Важливо**: це простий механічний перемикач на вході в екструдер, а не підтвердження, що філамент реально пройшов через шестерні/хотенд. Він спрацьовує (`true`/"Завантажено") навіть якщо пруток лише впритул піднесений до датчика, не проштовхнутий далі. Тому `load_filament`/`unload_filament` **не** блокуються і не звіряються з поточним `hw_switch_state` на боці прошивки (`Application::handleLoadFilament`/`handleUnloadFilament` перевіряють лише `printer_cmd_state_`/друк, а не сенсор) — і Android UI також не повинен ховати одну з дій залежно від статусу датчика.

---

## Правила кодування
- Arduino framework, без dynamic allocation без потреби
- Wi-Fi credentials і конфіг — через `FlashStore` (NVS), не в коді
- Non-blocking loop з `millis()`, без `delay()`
- Serial логи стислі, з префіксами: `[app]`, `[mqtt]`, `[ble]`, `[net]`
- Бізнес-логіка відділена від HAL
- Коментарі лише коли WHY неочевидний

---

## Збірка та прошивка
```bash
pio run -e esp32c6_release                    # збірка
pio run -e esp32c6_release -t upload          # прошивка
pio device monitor -b 115200                  # серійний монітор
```

---

## Оновлення цього файлу
**Оновлювати при**: зміні BLE протоколу або UUID, нових командах, новій апаратурі, зміні архітектурних шарів, зміні MQTT payload Bambu.
