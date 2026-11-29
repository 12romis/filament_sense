# BLE Contract v2

> **Source of truth для обох репозиторіїв.** Статус: **Draft** (заморожується в кінці F0, далі зміни лише разом у прошивці й застосунку). Замінює контракт v1 (лишився в тезі `arduino-final`). Зворотної сумісності з v1 немає ([ADR 0006](../adr/0006-ble-protocol-v2.md)).

## 1. Загальне

| Параметр | Значення |
|---|---|
| Роль ESP32 | GATT Server (peripheral), NimBLE (ESP-IDF v6.1) |
| Роль Android | GATT Client (central) |
| Версія протоколу | `2` (DIS `0x2A28` + байт версії в `STATE`) |
| Device name | `FilamentSense` (налаштовується: `ble.name`) |
| Appearance | `0x0540` (Generic Sensor) |
| MTU | пристрій приймає до 247; **клієнт мусить узгодити MTU ≥ 100** до підписки |
| Порядок байтів | little-endian |
| Текст | UTF-8 |
| Безпека | LE Secure Connections + bonding; усі характеристики кастомного сервісу — encrypted |
| Максимум bond'ів | 2 (найстаріший замінюється під час pairing window) |

## 2. Сервіси та характеристики

Базовий UUID кастомного сервісу: `6ab7xxxx-cf0c-4a31-bff2-b42590dc21b7`.

| Назва | UUID | Властивості | Формат |
|---|---|---|---|
| **FilamentSense v2 service** | `6ab70001-cf0c-4a31-bff2-b42590dc21b7` | — | — |
| `STATE` | `6ab70010-cf0c-4a31-bff2-b42590dc21b7` | Read, Notify (enc) | binary, §3 |
| `PRINTER` | `6ab70011-cf0c-4a31-bff2-b42590dc21b7` | Read, Notify (enc) | JSON ≤ 240 Б, §6 |
| `POWER` | `6ab70012-cf0c-4a31-bff2-b42590dc21b7` | Read, Notify (enc) | binary 16 Б, §3a (F8, зарядна станція) |
| `CMD` | `6ab70020-cf0c-4a31-bff2-b42590dc21b7` | Write with response (enc), до 512 Б (long write дозволено) | JSON, §4 |
| `EVT` | `6ab70021-cf0c-4a31-bff2-b42590dc21b7` | Notify (enc) | фреймований JSON, §5 |
| `HISTORY` | `6ab70030-cf0c-4a31-bff2-b42590dc21b7` | Notify (enc) | binary, §7 |
| **Device Information** | `0x180A` | Read (open) | `0x2A24` Model = `FilamentSense`, `0x2A26` Firmware Rev = `2.0.0`, `0x2A28` Software Rev = `proto=2` |
| **Generic Attribute** | `0x1801` | — | Service Changed (індикація після оновлення прошивки → Android скидає GATT-кеш) |

## 3. `STATE` — 44 байти, версія 1

Пристрій надсилає `STATE` одразу після того, як клієнт увімкнув на ньому notify, далі — при кожній зміні (не частіше ніж раз на 500 мс) і щонайменше раз на 60 с.

| Зсув | Тип | Поле | Примітка |
|---|---|---|---|
| 0 | u8 | `version` | `1` |
| 1 | u8 | `spool_state` | 0 NONE · 1 ACTIVE · 2 REMOVED · 3 SUSPECT_NEW · 4 FINISHED |
| 2 | u16 | `flags` | §3.1 |
| 4 | f32 | `gross_g` | NaN, якщо `weight_valid=0` |
| 8 | f32 | `remaining_g` | NaN, якщо немає котушки |
| 12 | f32 | `consumed_g` | NaN, якщо немає котушки |
| 16 | u16 | `remaining_tol_g` | похибка залишку (± г), 0 — невідомо |
| 18 | u16 | — | резерв (0) |
| 20 | u32 | `spool_id` | 0 — немає котушки |
| 24 | u32 | `baseline_ts` | Unix с, 0 — невідомо |
| 28 | i16 | `temp_c_x100` | `INT16_MIN`, якщо `env_valid=0` |
| 30 | u16 | `humidity_x100` | % × 100 |
| 32 | u16 | `pressure_hpa_x10` | гПа × 10 |
| 34 | u8 | `printer_state` | 0 unknown · 1 idle · 2 prepare · 3 running · 4 pause · 5 finish · 6 failed · 7 offline |
| 35 | u8 | `printer_cmd_state` | 0 idle · 1 heating · 2 waiting_reprint |
| 36 | u32 | `device_ts` | Unix с, 0 — час не синхронізовано |
| 40 | u32 | `uptime_s` | |

### 3.1 `flags`

| Біт | Назва | Значення 1 |
|---|---|---|
| 0 | `weight_valid` | ваги відкалібровані й дають значення |
| 1 | `weight_stable` | `gross_g` — стабільний вимір |
| 2 | `during_print` | вимір під час друку (натяг прутка спотворює вагу) |
| 3 | `env_valid` | дані BME280 дійсні |
| 4 | `wifi_up` | Wi-Fi підключено |
| 5 | `printer_link` | MQTT принтера підключено |
| 6 | `time_synced` | SNTP синхронізовано |
| 7 | `calibrated` | є калібрування ваг |
| 8 | `filament_known` | принтер повідомив стан датчика філаменту |
| 9 | `filament_present` | датчик філаменту в екструдері спрацював (див. CLAUDE.md про обмеження датчика) |
| 10 | `pairing_window` | відкрите вікно сполучення |
| 11 | `config_incomplete` | бракує обов'язкового конфігу (Wi-Fi) |
| 12 | `spool_plausible` | `implied_core` котушки в допустимому діапазоні |
| 13 | `cloud_link` | MQTT на VPS підключено (F7) |
| 14 | `power_on_battery` | F8: відключення світла підтверджене, станція на батареї |
| 15 | `power_link` | F8: є свіжі дані станції (деталі — `POWER`) |

## 3a. `POWER` — 16 байт, версія 1 (F8)

Знімок зарядної станції BLUETTI. Нотифікація — після кожного опитування станції і не рідше раз на 60 с, поки `bluetti.enabled`; одразу після підписки. Little-endian.

| Зсув | Тип | Поле |
|---|---|---|
| 0 | u8 | версія = 1 |
| 1 | u8 | `soc`, % |
| 2 | u16 | вхід AC (мережа), Вт |
| 4 | u16 | вхід DC (сонце), Вт |
| 6 | u16 | вихід AC, Вт |
| 8 | u16 | вихід DC, Вт |
| 10 | u16 | напруга мережі ×0,1 В (без мережі — шум 1–2 В) |
| 12 | u16 | «вистачить на», хв, за згладженим навантаженням (0 — невідомо) |
| 14 | u8 | прапорці: bit0 grid, bit1 charging, bit2 ac_on, bit3 dc_on, bit4 on_battery (підтверджене відключення), bit5 fresh, bit6 enabled |
| 15 | u8 | вік показання, хв (≤ 255) |

## 4. `CMD` — команди (JSON)

Формат: плоский об'єкт `{"seq": <u16>, "cmd": "<name>", ...аргументи}`. `seq` — лічильник клієнта (1…65535, з переповненням). Write with response означає лише «прийнято в чергу». Результат завжди приходить в `EVT` з тим самим `seq`.

Таймаути клієнта: за замовчуванням 3 с; `new_spool`, `calib_zero`, `calib_known` — 20 с.

### 4.1 Сервісні

| `cmd` | Аргументи | `res` при успіху |
|---|---|---|
| `get_info` | — | `{"fw":"2.0.0","idf":"v6.1.0","proto":2,"mac":"…","uptime":123,"heap_min":81234,"rssi":-61,"reset":"poweron"}` |
| `get_state` | — | `{}` + позачерговий `STATE` |
| `get_config` | — | повний конфіг (§8), секрети замасковано |
| `set_config` | `"patch": {…}` | `{"restart":["wifi","bambu"]}` — підсистеми, які перезапускаються (без reboot) |
| `reboot` | — | `{}`, перезапуск через 500 мс |
| `factory_reset` | `"scope": "config"\|"spool"\|"calib"\|"history"\|"all"` | `{}` |
| `manual_report` | — | `{"queued":true}` |

### 4.2 Котушка

| `cmd` | Аргументи | `res` |
|---|---|---|
| `new_spool` | `spool_id` (u32, ≠0), `name` (≤ 31 Б), `nominal` (г, 50…10000), `core`? (г) | `{"gross":1243.1,"baseline_ts":1795000000,"implied_core":243.1,"plausible":true,"net_start":1000}` |
| `activate_spool` | `spool_id`, `name`, `nominal`, `core`?, `baseline` (г), `baseline_ts` | `{"remaining":512.4,"plausible":true}` |
| `update_spool` | `spool_id`, `name`?, `nominal`?, `core`? | `{"net_start":1000,"remaining":512.4}` |
| `archive_spool` | `spool_id` | `{}` → `spool_state = NONE` |

`new_spool` чекає стабільного виміру до 15 с, інакше `not_stable`. Пристрій зберігає лише активну котушку; список котушок живе в застосунку.

### 4.3 Калібрування

| `cmd` | Аргументи | `res` |
|---|---|---|
| `calib_get` | — | `{"offset":-87268,"upg":24.6356,"calibrated":true}` |
| `calib_zero` | — | `{"offset":-87268}` (порожня платформа, стабільно) |
| `calib_known` | `grams` (> 0) | `{"upg":24.6356,"check_g":500.2}` |
| `calib_stream` | `on` (bool) | `{}`; далі події `calib_raw` 5 Гц, автовимкнення через 120 с |

### 4.4 Історія

| `cmd` | Аргументи | `res` |
|---|---|---|
| `history_info` | — | `{"count":8640,"oldest":1792400000,"newest":1795000000,"period":300,"capacity":21760}` |
| `history_sync` | `since` (Unix с, 0 — усе), `limit`? (сторінка; без нього — усе) | `{"count":288}` (≤ `limit`); далі потік `HISTORY`, завершується end-кадром. Клієнт запитує сторінками (застосунок — по 500), доки `count == limit`, щоб між сторінками виконувались інші команди |
| `history_cancel` | — | `{}`; зупиняє `history_sync`, що виконується (кінцевий кадр усе одно надходить) |
| `history_sync` з `kind: "power"` | `since`, `limit`?, `kind` | те саме, але лише записи живлення (§7); без `kind` записи живлення пропускаються |
| `bluetti_status` | `forget`? (bool — забути станцію й шукати знову) | `{"enabled":true,"found":true,"name":"AC50P…","polls":12,"failures":1,"last_error":"","poll_ms":2480,"fresh":true}` (`poll_ms` — тривалість останнього опитування) |

### 4.5 Принтер (поведінка як у v1)

| `cmd` | Аргументи | `res` / помилки |
|---|---|---|
| `get_printer_status` | — | `{}` + `PRINTER` (або pushall, якщо кешу ще немає) |
| `heat_bed` | `target` (0…110) | `{"steps":5}` · `busy`, `printer_offline` |
| `heat_nozzle` | `target` (0…300) | `{}` · `busy`, `printer_offline` |
| `printer_cancel` | — | `{}` — скасовує ступінчастий нагрів / очікування reprint |
| `reprint` | `file`?, `bed`? (°C 0…110; без нього — `printer.reprint_bed_c`) | `{"bed":60}` · `busy`, `printing`, `no_file`, `printer_offline` |
| `load_filament` | `target_temp`? (дефолт з конфігу) | `{}` · `busy`, `printing` |
| `unload_filament` | — | `{}` · `busy`, `printing` |
| `list_files` | — | `{"files":["a_plate_1.gcode",…]}` (≤ 10, від найновішого) |

## 5. `EVT` — відповіді й події

### 5.1 Фреймування

Кожна нотифікація: `[hdr u8][msg_id u8][фрагмент UTF-8 JSON]`.

- `hdr` bit0 = `more` (1 — далі будуть фрагменти того ж повідомлення); bit1–7 — резерв (0).
- `msg_id` — лічильник пристрою (0…255), однаковий у всіх фрагментах одного повідомлення.
- Клієнт склеює фрагменти з однаковим `msg_id`, поки не прийде `more = 0`. Максимальна довжина повідомлення — 2048 Б. Фрагменти одного повідомлення не перемежовуються з іншими.

### 5.2 Відповідь на команду

```json
{"seq":12,"ok":true,"res":{"gross":1243.1,"plausible":true}}
{"seq":13,"ok":false,"err":"not_stable","msg":"weight not stable for 15 s"}
```

| `err` | Значення |
|---|---|
| `invalid_json` | не вдалося розібрати JSON (`seq` може бути відсутній → `0`) |
| `unknown_cmd` | невідома команда |
| `invalid_args` | бракує аргументу або значення поза діапазоном; `msg` називає поле |
| `busy` | інша операція принтера виконується |
| `printing` | заборонено під час друку |
| `not_stable` | вага не стабілізувалась за таймаут |
| `not_calibrated` | немає калібрування ваг |
| `no_spool` / `spool_mismatch` | немає активної котушки / інший `spool_id` |
| `printer_offline` | немає MQTT-з'єднання з принтером |
| `no_file` | немає файлу для reprint |
| `queue_full` | черга команд переповнена, повторити пізніше |
| `internal` | внутрішня помилка; `msg` — деталі |

### 5.3 Асинхронні події

Мають поле `evt` замість `seq`:

| `evt` | Поля | Коли |
|---|---|---|
| `spool_removed` | `gross` | платформа стабільно порожня |
| `spool_returned` | `gross`, `spool_id` | повернули ту саму котушку (±30 г) |
| `suspect_new` | `gross`, `delta` | на платформі інша вага → «нова котушка?» |
| `spool_finished` | `spool_id` | runout-датчик принтера |
| `threshold` | `level` (`warn`\|`crit`), `remaining` | перетин порогу залишку |
| `humidity` | `level` (`warn`\|`crit`\|`ok`), `h` | перетин порогу вологості |
| `print` | `type` (`started`\|`finished`\|`stopped`\|`failed`\|`paused`), `file`, `reason`? | подія друку |
| `power` | `type` (`outage_started`\|`outage_ended`\|`soc_warn`\|`soc_crit`\|`fully_charged`\|`link_lost`\|`link_restored`), `soc`, `out_w`, `runtime_min`, `duration_s`, `soc_used` | зарядна станція BLUETTI (F8): відключення світла, рівні заряду, зв'язок; ті самі події йдуть у Telegram |
| `config_changed` | `keys` | конфіг змінено (зокрема з консолі) |
| `calib_raw` | `raw`, `g`, `stable` | під час `calib_stream` |
| `history_done` | `count` | завершено `history_sync` (дублює end-кадр) |

## 6. `PRINTER` — JSON

Ключі як у v1: `gs` gcode_state · `f` файл · `nt`/`ntt` сопло °C / ціль · `bt`/`btt` стіл °C / ціль · `pct` прогрес % · `rem` хв · `ly`/`tly` шар / усього · `err` код помилки (якщо ≠ 0) · `fil` датчик філаменту (якщо відомий).

```json
{"gs":"RUNNING","f":"file.3mf","nt":"254.9","ntt":255,"bt":"65.0","btt":65,"pct":67,"rem":22,"ly":95,"tly":166,"fil":true}
```

Нотифікація — при оновленні телеметрії, не частіше ніж раз на 2 с.

## 7. `HISTORY` — binary

Кадр: `[type u8][count u8][chunk_seq u16][records…]`.

- `type`: `1` — дані, `2` — кінець (count = 0, `chunk_seq` = загальна кількість кадрів даних).
- `count` записів по 24 Б (при MTU 247 — до 10 записів у кадрі).

Запис (24 Б):

| Зсув | Тип | Поле |
|---|---|---|
| 0 | u32 | `ts` (Unix с) |
| 4 | u32 | `spool_id` (0 — немає) |
| 8 | f32 | `gross_g` (NaN — недійсний) |
| 12 | i16 | `remaining_g` (`INT16_MIN` — немає) |
| 14 | i16 | `temp_c_x100` (`INT16_MIN` — немає) |
| 16 | u16 | `humidity_x100` |
| 18 | u16 | `pressure_hpa_x10` |
| 20 | u8 | `flags`: bit0 weight_stable, bit1 during_print, bit2 env_valid, bit3 printer_running, bit7 power_record |
| 21 | u8 | резерв |
| 22 | u16 | резерв |

Клієнт дедуплікує записи за `ts`. Записи без синхронізованого часу (`ts` < 1 700 000 000) пристрій у журнал не пише.

**Записи живлення (F8, `flags` bit7):** той самий журнал, раз на `history_period_s`, поки є свіжі дані станції, плюс по одному на початку й наприкінці відключення. Поля: `spool_id` = `soc | power_flags << 8 | runtime_min << 16` (прапорці як у §3a), `gross_g` = напруга мережі, В; `remaining_g` = вихід AC, Вт; `temp_c_x100` = вихід DC, Вт; `humidity_x100` = вхід AC, Вт; `pressure_hpa_x10` = вхід DC, Вт. Надсилаються лише з `history_sync{kind:"power"}`. `history_info.count` рахує обидва види.

## 8. Конфіг (`get_config` / `set_config`)

```json
{
  "v": 1,
  "wifi":    {"ssid": "home", "has_pass": true},
  "tz":      "EET-2EEST,M3.5.0/3,M10.5.0/4",
  "telegram":{"enabled": true, "has_token": true, "chat": "123456"},
  "bambu":   {"enabled": true, "host": "192.168.0.103", "serial": "01P00A…", "has_code": true},
  "alerts":  {"warn": 300, "crit": 100, "hyst": 20, "hum_warn": 40, "hum_crit": 50},
  "scale":   {"stable_range_g": 2, "history_period_s": 300, "core_min_g": 80, "core_max_g": 450, "net_tolerance_pct": 3},
  "printer": {"bed_step_c": 9, "bed_step_s": 15, "reprint_bed_c": 55, "load_temp_c": 220},
  "cloud":   {"enabled": false, "uri": "", "user": "", "has_pass": false},
  "ble":     {"name": "FilamentSense"},
  "bluetti": {"enabled": true, "poll_s": 60},
  "power":   {"capacity_wh": 512, "soc_warn": 30, "soc_crit": 15, "outage_delay_s": 60, "pause_print_soc": 0}
}
```

- `set_config.patch` містить лише змінені ключі. Секрети передаються відкрито в patch (`"wifi":{"pass":"…"}`, `"telegram":{"token":"…"}`, `"bambu":{"code":"…"}`, `"cloud":{"pass":"…"}`), але ніколи не повертаються — лише `has_*`. Канал зашифрований bonding'ом.
- Порожній рядок секрету = видалити.
- Помилки валідації: `invalid_args`, `msg` = `"alerts.crit must be < alerts.warn"`.

## 9. З'єднання і сполучення

**Advertising:** 30 мс протягом 30 с після старту або розриву, далі 300 мс. Пакет: flags + 128-bit UUID сервісу; ім'я — у scan response. Під час з'єднання advertising продовжується, якщо є вільний слот (максимум 2 з'єднання).

**Параметри з'єднання:** supervision timeout 4 с. Інтервал задає клієнт: `HIGH` на час налаштування з'єднання, далі `LOW_POWER`.

**Сполучення:**
1. Нерозпізнаний клієнт намагається прочитати або підписатися → ATT Insufficient Encryption → Android запускає pairing.
2. Пристрій приймає pairing лише у **pairing window** — 2 хв після довгого (≥ 3 с) натискання кнопки 1; LED блимає, `flags.pairing_window = 1`. Поза вікном pairing відхиляється, і застосунок показує «натисни й утримуй кнопку на пристрої». Після першого успішного pairing вікно закривається одразу (одне натискання — один телефон).
3. Метод: Just Works (LE SC). Фізична присутність замінює passkey.

**Послідовність клієнта після connect:**
1. Шифрування (автоматично для bonded).
2. `requestMtu(247)`.
3. Notify: `EVT` → `STATE` → `PRINTER` → `HISTORY`.
4. Пристрій одразу шле `STATE` (і `PRINTER`, якщо є кеш).
5. `get_info` → перевірка `proto == 2`.
6. `history_sync{since = max(ts) у локальній БД}`.

## 10. Зміни відносно v1

| v1 | v2 |
|---|---|
| `SPOOL_DATA` + `ENV_DATA` | один `STATE` |
| `CMD` write without response, без відповіді | `CMD` з `seq` + відповідь в `EVT` |
| `CONFIG` (лише `mqtt_host`) | `get_config` / `set_config` з повною схемою |
| `FILES_LIST` (read long) | `list_files` → відповідь в `EVT` |
| `save_baseline`, `set_tare` | `new_spool`, `activate_spool`, `update_spool`, `archive_spool` |
| `set_threshold` (не реалізовано у прошивці) | `set_config{"patch":{"alerts":…}}` |
| без шифрування | LE SC bonding, pairing window |
