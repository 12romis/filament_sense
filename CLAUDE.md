# FilamentSense — ESP32-C6 Firmware (v2, ESP-IDF)

## Що це
ESP32-C6 пристрій на **ESP-IDF v6.1 без Arduino**. Зважує котушку з філаментом (4 тензодатчики → HX711), міряє температуру/вологість/тиск у боксі (BME280), слухає принтер Bambu P1S через MQTT по Wi-Fi, надсилає звіти й алерти в Telegram і віддає все Android-застосунку через BLE (контракт v2).

- План і стан робіт: `docs/refactor-plan.md` (етапи F0–F7, A0–A5)
- Архітектурні рішення: `docs/adr/` (0001–0008)
- BLE-протокол (джерело правди для обох репо): `docs/shared/02_ble_contract_v2.md`

## Пов'язаний проєкт
**Android-застосунок**: `../AndroidStudioProjects/FilamentSenseApp/` — BLE central. Прошивка — peripheral. Протокол v2 несумісний з v1: прошивка і застосунок оновлюються разом.

---

## Апаратура
| Що | Піни / адреса |
|---|---|
| Модуль | ESP32-C6FH4, вбудована flash **4 МБ** (не 8): OTA-слоти по 1,75 МБ, образ ~1,6 МБ |
| HX711 (міст із 4 тензодатчиків) | DOUT GPIO4, SCK GPIO3 |
| BME280 (I²C) | SDA GPIO6, SCL GPIO7, адреса 0x76 (SDO→GND) |
| Кнопка 1 | GPIO18 — довге натискання (≥ 3 с) = вікно BLE-сполучення на 2 хв |
| Кнопка 2 | GPIO19 — коротке натискання = ручний звіт у Telegram |
| LED | GPIO15 — advertising / підключено / вікно сполучення / «не відкалібровано» |

Піни — лише в `main/hardware_config.hpp`. Усе інше налаштовується в рантаймі (NVS).

---

## Архітектура
```
main/                         composition root: створює сервіси, запускає таски
components/
  domain/                     ЧИСТИЙ C++17 без IDF, host-тести: ваговий фільтр, облік котушки,
                              алерти, план нагріву, витрата за друк, монітор принтера, живлення (BLUETTI),
                              останні файли, тексти Telegram, модель конфігу і ключі
  protocol/                   кодеки BLE v2 (STATE 44 Б, фреймування EVT, JSON-escape), без IDF
  bambu_codec/                Bambu MQTT JSON ↔ domain (cJSON), без IDF
  config_json/                get_config / set_config (cJSON), без IDF
  drivers/                    hx711, bme280, buttons, status_led (логіка кнопок/LED/компенсації — чиста)
  history_ring/               кільцевий журнал історії на flash (через інтерфейс FlashIO), без IDF
  bluetti/                    протокол зарядної станції BLUETTI (Modbus, AC50P, шифрована сесія), без IDF API;
                              крипто через PSA (mbedTLS 4 в IDF / TF-PSA-Crypto на хості)
  platform/                   config_store (NVS + міграція з Arduino), wifi_manager, time_service,
                              history_log (адаптер розділу history)
  services/                   sensor_service, app_core, notifier, bambu_client, ble_gateway, bluetti_client,
                              dev_console
test/host/                    GoogleTest для чистих компонентів
tools/ble_cli.py              тестер BLE-протоколу (bleak)
```
Правила залежностей: `domain`/`protocol`/`*_codec` не залежать від IDF; `drivers` не знають про бізнес-логіку; `services` збирають усе разом.

### Таски
| Таск | Що робить |
|---|---|
| `sensor` (prio 6, 10 мс) | HX711 → `ScaleFilter`, BME280 раз на 60 с, кнопки, LED; шле події в `app_core` |
| `app_core` (prio 5) | **єдиний власник стану** (ADR 0004): котушка, алерти, принтер, конфіг, команди |
| `notifier` (prio 3) | Telegram: черга, TLS, повтори |
| `ble_cmd` (prio 4) | розбирає CMD з BLE, викликає `app_core.call()` |
| `bluetti` (prio 3) | опитування станції BLUETTI як BLE central: підключився → handshake → регістри → відключився |
| NimBLE host, esp-mqtt, esp_timer | системні таски IDF; колбеки лише копіюють дані в черги |

Інші таски ніколи не змінюють доменний стан напряму — тільки події/команди в `app_core`.

### Облік котушки (ADR 0005)
- Калібрування ваг (нуль + коефіцієнт) і котушка — різні речі.
- `new_spool` бере **свіжий стабільний** вимір як baseline. `remaining = net_start − (baseline − поточна вага)`, `net_start` = номінал або `baseline − core`, якщо вага core відома (необов'язково).
- Перевірка правдоподібності: `baseline − номінал` має бути в межах 80–450 г.
- Стани: none / active / removed / suspect_new / finished. Кінець котушки визначає датчик філаменту принтера, а не вага.

---

## Bambu MQTT

Брокер принтера: `mqtts://<host>:8883`, користувач `bblp`, пароль — access code, топіки `device/<serial>/report` і `device/<serial>/request`. Сертифікат самопідписаний, тому TLS до принтера без перевірки (`CONFIG_ESP_TLS_SKIP_SERVER_CERT_VERIFY`). **Будь-яке інше TLS-з'єднання мусить передавати CA або `esp_crt_bundle`.** Повідомлення до 16 КБ збираються з фрагментів.

### Повторний друк (`project_file`)
`sequence_id` = `"1"` (так ехо нашої команди не перезаписує learned-параметр плити). **`ams_mapping` не може бути `[]`** — принтер мовчки ігнорує команду; без AMS — `[-1]`. Реалізація: `bambu::buildProjectFile()`. Перед друком стіл гріється ступінчасто (M190 кроками `printer.bed_step_c` кожні `printer.bed_step_s`), до `bed` з команди або `printer.reprint_bed_c`.

### Завантаження/вивантаження філаменту (без AMS)
Реверс-інжинірена `ams_change_filament` (**не перевірена на реальному принтері**): завантажити — `ams_id 255, slot_id 0, target 254, curr_temp, tar_temp`; вивантажити — `ams_id 255, slot_id 255, target 255`. Блокуються під час друку й під час ступінчастого нагріву.

### Витрата за друк
«Витрачено X г» = вага в простої перед стартом − стабільна вага через 30 с після фінішу (`PrintTracker`). Старт (файл, вага, час) зберігається в NVS (`fs_spool:print`), тож після рестарту посеред друку (відключення світла, прошивка) облік відновлюється, якщо принтер друкує той самий файл; без збереженого старту — лише повідомлення про фініш.

### Датчик філаменту `hw_switch_state`
Механічний перемикач на вході в екструдер (0/1). Спрацьовує, навіть якщо пруток лише піднесений до датчика, тож **load/unload не звіряються з ним**, і UI не повинен ховати дії за його станом. Перехід 1→0 під час друку = котушка закінчилась (`spool_finished`). У BLE — прапорці `filament_known` / `filament_present` у `STATE` і `fil` у `PRINTER`.

---

## Зарядна станція BLUETTI (F8, `docs/bluetti-plan.md`)
`bluetti_client` (BLE central) раз на `bluetti.poll_s` підключається до `AC50P*`, проходить шифрований handshake (`components/bluetti`, PSA), читає регістри й відключається. `app_core` → `PowerPolicy` → Telegram/`EVT power`, `POWER` (0x0012), прапорці `STATE` 14–15, записи живлення в журналі історії (`flags` bit7, лише `history_sync{kind:"power"}`). Ключі `bluetti.*`, `power.*` (схема конфігу v2, міграція v1 у `config_store`). Клієнт стартує **після** `BleGateway::start()` — інакше виклики NimBLE до `nimble_port_init` дають цикл перезавантажень.

## BLE-сполучення
Нове сполучення приймається лише у вікні після утримання кнопки 1; вікно закривається після першого успішного bond. **Рішення приймається в `ble_hs_cfg.store_write_cb`** (запис нових ключів), а не на `BLE_GAP_EVENT_PARING_COMPLETE`: NimBLE шле цю подію й тоді, коли bonded-телефон лише відновлює шифрування. Колбек ставиться в `sync`, бо старт хоста (`ble_hs_pvcy`) повторно викликає `ble_store_config_init()` і перезаписує його.

## Історія (F5, ADR 0007)
Розділ `history` (320 КБ, ≈ 47 днів): сектори 4 КБ, 170 записів по 24 Б, CRC-16 у кожному записі, найстаріший сектор стирається при переповненні. `app_core` пише запис кожні `scale.history_period_s` лише з синхронізованим часом; `ble_gateway` віддає його командою `history_sync{since}` кадрами `HISTORY`.

## Конфігурація
Увесь змінний конфіг — у NVS (`domain::DeviceConfig`), секрети тільки на запис. Ключі — `cfg keys` у консолі або контракт v2 §8. Через BLE — `get_config` / `set_config{patch}`, з консолі — `cfg set <ключ> <значення>`. Перезапускаються лише змінені підсистеми.

Розділ NVS **має лишатися на 0x9000 розміром 0x5000** — як в Arduino-збірці, інакше старі дані зітруться й міграція не спрацює. Після міграції (`fs_meta:migrated=1`) старий namespace `filamentsense` стирається (`ConfigStore::purgeLegacy`).

## Консоль (USB Serial/JTAG, `fs> `)
`weight`, `env`, `status`, `report`, `calib show|zero|known <г>`, `spool show|new <номінал> [core=<г>] [назва]|update …|archive`, `printer status|files|heat_bed|heat_nozzle|cancel|reprint [файл] [bed=<C>]|load [C]|unload`, `cfg show|migration|keys|set`, `power status|on|off|read|forget|poll <с>` (станція BLUETTI), `diag`, `reboot`.

---

## Правила кодування
- ESP-IDF v6.1, C++17 (IDF збирає gnu++26), без exceptions/RTTI, `-Werror`.
- Таски й черги статичні (`xTaskCreateStatic`, `xQueueCreateStatic`); heap — лише TLS, cJSON, NimBLE, одноразові буфери.
- Нова логіка без заліза → у чистий компонент + host-тест.
- Колбеки IDF/NimBLE нічого не блокують: копіюють і кладуть у чергу.
- Жодних секретів у коді й логах (токен Telegram — в URL, тому URL не логуємо).
- Логи `ESP_LOGx` з тегами `fs.<модуль>`.
- Коментарі — лише коли WHY неочевидний.

## Збірка, тести, прошивка
- VS Code + розширення ESP-IDF (v6.1): Build → Flash → Monitor на нативному USB плати.
- CLI: `source ~/.espressif/tools/activate_idf_v6.1.sh && idf.py build flash monitor`
- Host-тести: `cmake -S test/host -B build-host && cmake --build build-host && ctest --test-dir build-host`
- Нові керовані компоненти (`espressif/mqtt`, `espressif/cjson`) фіксуються в `dependencies.lock`.

## Оновлення цього файлу
Оновлювати при: зміні BLE-протоколу, нових командах чи ключах конфігу, новій апаратурі або пінах, зміні шарів чи тасків, зміні payload Bambu MQTT, зміні таблиці розділів.
