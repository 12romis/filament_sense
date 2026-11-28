# FilamentSense — індекс контексту

Проєкт — два репозиторії, які працюють у парі по BLE.

| Репо | Роль | Локально |
|---|---|---|
| `github.com/12romis/filament_sense` | ESP32-C6 firmware (ESP-IDF v6.1). BLE-сервер, HX711, BME280, Bambu MQTT, Telegram. | `filament_sense/` |
| `github.com/12romis/filament_sense_app` | Android app (Kotlin/Compose). BLE-клієнт, Room, графіки. | `filament_sense_app/` |

## Коли який документ читати

| Ситуація | Файл |
|---|---|
| Перше знайомство, що де лежить | `01_architecture.md` |
| BLE: UUID, payload, команди, помилки, сполучення | `02_ble_contract_v2.md` |
| План робіт і що вже зроблено | `../refactor-plan.md` |
| Чому так вирішили | `../adr/` |

## Ключові факти

- Прошивка має **1 фізичний слот ваги** (1 HX711, 4 тензодатчики в одному мості). Застосунок тримає N котушок у БД, активна — одна; пристрій знає лише активну.
- Wi-Fi і BLE працюють одночасно.
- Порядок байтів — **little-endian** на обох боках.
- Протокол **v2 несумісний з v1**: UUID, формати й команди змінено, потрібне BLE-сполучення. Прошивка й застосунок оновлюються разом; зміни контракту — одночасно в обох репо.

## Правила роботи

- ESP32: ESP-IDF без Arduino, чиста логіка в host-тестованих компонентах, стан лише в `app_core`, жодних секретів у коді.
- Android: Clean Architecture (`ui → domain ← data`), StateFlow, Hilt, dark-only тема, immutable UI state (`data class XxxUiState`).
- Обидва: пояснювати кожну зміну перед реалізацією.
