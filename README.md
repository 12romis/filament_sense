# FilamentSense

ESP32-C6 ваги для котушки з філаментом: стежать за залишком і умовами зберігання (температура, вологість, тиск), слухають принтер Bambu Lab P1S, надсилають звіти й алерти в Telegram і передають усе Android-застосунку через BLE.

Прошивка v2 написана на **ESP-IDF v6.1 без Arduino**.

| Документ | Що в ньому |
|---|---|
| [`docs/refactor-plan.md`](docs/refactor-plan.md) | план і стан робіт (F0–F7, A0–A5) |
| [`docs/adr/`](docs/adr/README.md) | архітектурні рішення |
| [`docs/shared/02_ble_contract_v2.md`](docs/shared/02_ble_contract_v2.md) | BLE-протокол для прошивки й застосунку |
| [`CLAUDE.md`](CLAUDE.md) | архітектура, правила, нюанси Bambu MQTT |

---

## Що вміє
- **Вага**: HX711 10 SPS → відкидання викидів → медіана → детектор стабільності; калібрування з консолі або застосунку.
- **Облік котушки** без ваги порожньої котушки: свіжий вимір при реєстрації, перевірка правдоподібності номіналу, стани «знята / повернута / схоже, інша / закінчилась».
- **Алерти**: залишок (300 / 100 г, гістерезис), вологість у боксі (40 / 50 %, мінімальна тривалість), кінець котушки за датчиком філаменту принтера.
- **Принтер Bambu P1S**: телеметрія, події друку, витрата філаменту за друк, ступінчастий нагрів столу, повторний друк із вибором температури столу, завантаження/вивантаження філаменту.
- **Telegram**: статус, події друку, алерти — локальним часом.
- **BLE v2**: один пакет живих даних, команди з підтвердженням, сполучення лише у вікні після довгого натискання кнопки.

---

## Компоненти
- ESP32-C6 (ESP32-C6FH4, вбудована flash 4 МБ)
- 4 тензодатчики + 1 модуль HX711
- BME280 (GY-BME280-3.3)
- 2 кнопки, LED з резистором 150 Ом
- Bambu Lab P1S (необов'язково)

## Підключення

| Модуль | Контакт | ESP32-C6 |
|---|---|---|
| HX711 | DT (DOUT) / SCK / VCC / GND | GPIO4 / GPIO3 / 3V3 / GND |
| BME280 | SDA / SCL / VCC / GND | GPIO6 / GPIO7 / 3V3 / GND |
| BME280 | SDO / CSB | GND (адреса 0x76; VCC → 0x77) / VCC (режим I²C) |
| Кнопка 1 | → GND | GPIO18 (внутрішній pull-up) |
| Кнопка 2 | → GND | GPIO19 (внутрішній pull-up) |
| LED | анод через резистор | GPIO15, катод на GND |

Якщо на платі BME280 немає pull-up на SDA/SCL — підтягнути їх через 4,7 кОм до 3V3.

| Кнопка | Дія |
|---|---|
| 1 (GPIO18), утримати ≥ 3 с | відкрити вікно BLE-сполучення на 2 хв (LED часто блимає) |
| 2 (GPIO19), коротко | ручний звіт у Telegram |

| LED | Значення |
|---|---|
| короткий спалах раз на 2 с | чекає на підключення по BLE |
| горить | застосунок підключено |
| часто блимає | відкрите вікно сполучення |
| три спалахи раз на 2 с | ваги не відкалібровані |

---

## Збірка й прошивка
**VS Code:** розширення «ESP-IDF» → обрати встановлену v6.1 → `ESP-IDF: Set Espressif Device Target` = `esp32c6` → Build → Flash (порт нативного USB плати) → Monitor. Консоль — USB Serial/JTAG.

**CLI:**
```bash
source ~/.espressif/tools/activate_idf_v6.1.sh
idf.py build flash monitor
```

**Host-тести** (чиста логіка без заліза; в оболонці **без** активованого ESP-IDF — інакше його тулчейн підміняє системний `ld`):
```bash
cmake -S test/host -B build-host && cmake --build build-host && ctest --test-dir build-host
```

При першому старті v2 прошивка переносить зі старої Arduino-прошивки калібрування, поточну котушку, адресу принтера і список файлів для повторного друку (`cfg migration`). Серійний номер і access code принтера, Wi-Fi і Telegram потрібно ввести заново.

## Перше налаштування
Основний шлях — застосунок (BLE: `set_config`). До того часу або для налагодження — консоль:
```
cfg set wifi.ssid <мережа>
cfg set wifi.pass <пароль>
cfg set telegram.token <токен бота>
cfg set telegram.chat <chat id>
cfg set telegram.enabled true
cfg set bambu.host <ip принтера>
cfg set bambu.serial <серійний номер>
cfg set bambu.code <access code>
cfg set bambu.enabled true
```
Перелік ключів — `cfg keys`. Калібрування: `calib zero` на порожній платформі, потім `calib known <г>` з відомою вагою. Нова котушка: `spool new 1000 eSun PLA+`. Стан: `status`.

## BLE без телефону
```bash
pip install -r tools/requirements.txt
python tools/ble_cli.py get_info
python tools/ble_cli.py monitor --seconds 30
python tools/ble_cli.py new_spool '{"spool_id":5,"nominal":1000,"name":"PLA"}'
```
Перед першим підключенням утримай кнопку 1 — без вікна сполучення пристрій відхилить новий bond.

---

![Пристрій](docs/images/device-3.png)
![Пристрій](docs/images/device-1.png)
![Пристрій](docs/images/device-2.png)
