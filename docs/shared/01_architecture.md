# Архітектура

## ESP32 firmware (`filament_sense/`, v2)

ESP-IDF v6.1 без Arduino. Повний опис шарів, тасків, конфігу й нюансів Bambu MQTT — у [`CLAUDE.md`](../../CLAUDE.md) прошивки, рішення — у [`docs/adr/`](../adr/README.md).

Коротко:
- `components/domain`, `protocol`, `bambu_codec`, `config_json` — чиста логіка без IDF, покрита host-тестами.
- `app_core` — єдиний власник стану; `sensor_service`, `bambu_client`, `notifier`, `ble_gateway`, `dev_console` спілкуються з ним через черги.
- Конфіг і секрети — у NVS, налаштовуються через BLE (`set_config`) або консоль.

## Android app (`filament_sense_app/`)

> Стан на 2026-11-28: клієнт протоколу **v2** — на гілці застосунку `feat/ble-v2` (етап A2), у `main` застосунку ще v1. Нижче описано структуру до A2; нові частини — `data/ble/protocol/` (STATE, EVT, команди), `DeviceRepository` з конфігом пристрою, `PrinterRepository`, прив'язка котушок до `spool_id`.

### Стек
- Kotlin 2.1.20, AGP 9.1.0, KSP 2.1.20-2.0.1
- Compose BOM 2025.03.00 + Material 3 (**dark only**)
- Navigation Compose 2.8.9, Hilt 2.51.1
- Room 2.7.0
- `com.github.weliem:blessed-android:2.5.2` (максимальна доступна версія, не оновлювати вище)
- Vico `compose-m3:2.0.1` (графіки)
- minSdk 31, targetSdk 36

### Архітектура: Clean Architecture + MVVM
```
ui (presentation)  →  domain  ←  data
```
Залежності тільки вниз. `domain` і `data` **не імпортують Compose**. Кольори в моделях — `Int` (ARGB).

### Структура (`app/src/main/java/com/filament/sense/`)
```
MainActivity.kt          # @AndroidEntryPoint, setContent { NavGraph() }
FilamentSenseApp.kt      # @HiltAndroidApp
di/
  AppModule.kt           # Room, SharedPreferences, репозиторії
  BleModule.kt           # BleManager
domain/
  model/
    SpoolSlot            # id, name, colorArgb, nominalWeightGrams, baselineWeight,
                         # remainingGrams, grossWeightGrams, hasFilament, isActive, startDate
    EnvData              # temperature, humidity, pressure
    DeviceState          # DISCONNECTED|SCANNING|CONNECTING|CONNECTED
    Measurement
  repository/            # інтерфейси SpoolRepository, DeviceRepository
  usecase/               # GetSpools, GetMeasurements, SetActiveSpool, SetBaseline,
                         # UpdateSpoolConfig
data/
  ble/
    GattConstants        # UUID — синхронізовані з прошивкою
    BleDataParser        # bytes ↔ models, JSON builders для CMD
    BleManager           # blessed: scan, connect, notify, write
  local/
    AppDatabase          # Room v1, fallbackToDestructiveMigration
    dao/SpoolDao, MeasurementDao
    entity/SpoolEntity, MeasurementEntity (CASCADE)
  repository/
    SpoolRepositoryImpl  # БД = source of truth; live BLE накладається на активну котушку
    DeviceRepositoryImpl
ui/
  theme/                 # Color (Primary=amber, Secondary=teal), Typography, Theme (dark)
  navigation/NavGraph    # sealed Screen + NavHost
  components/            # BottomNav, StatusBadge, ThresholdBar, DataRow, EnvDataCard,
                         # SpoolListItem
  screen/                # home/, scan/, spools/, spool/, settings/, analytics/
```

### Permissions (AndroidManifest.xml)
`BLUETOOTH_SCAN` (neverForLocation), `BLUETOOTH_CONNECT`, `POST_NOTIFICATIONS`.
**Runtime request у MainActivity відсутній — це баг.** Фікс в наступному завданні.

### SpoolRepositoryImpl ключова логіка
- `spools` = `spoolDao.getAllSpools() combine _liveBleData` → накладає BLE-дані на ту котушку, де `isActive=true`.
- Раз на 5 хв: якщо є live + активна — пише `MeasurementEntity` у Room, очищає старші 30 днів.
- Пороги (warning/critical/empty) у `SharedPreferences`, відправляються в ESP32 через CMD-char.

---

## Взаємодія ESP32 ↔ Android (протокол v2)

```
┌──────────────────────────────┐   BLE GATT (LE SC bonding)  ┌──────────────────────────┐
│ ESP32-C6                     │                             │ Android                  │
│  sensor ──► app_core ──┬────►│ STATE   notify (44 Б)  ────►│ живі дані                │
│  bambu_client ─────────┤     │ PRINTER notify (JSON)  ────►│ екран принтера           │
│                        ├────►│ EVT     відповіді/події ───►│ результати команд        │
│  ble_gateway ◄─────────┘◄────│ CMD     JSON із seq   ◄─────│ команди й конфіг         │
│  notifier ──► Telegram       │ HISTORY (F5)          ────►│ Room: історія            │
│  Wi-Fi ◄──► Bambu P1S MQTT   │                             │                          │
└──────────────────────────────┘                             └──────────────────────────┘
```

### Принцип
- ESP32 — єдине джерело вимірів і **єдиний власник активної котушки, калібрування й конфігу**. Застосунок тримає список котушок («паспорти») і надсилає `new_spool` / `activate_spool` / `update_spool` / `archive_spool`.
- Кожна команда має `seq` і отримує відповідь в `EVT`; асинхронні події (котушку зняли, поріг, друк, конфіг змінено) — теж в `EVT`.
- Telegram і Bambu MQTT працюють на пристрої незалежно від BLE.
- Деталі — [`02_ble_contract_v2.md`](02_ble_contract_v2.md).
