Архітектура, BLE протокол, MQTT payload — у CLAUDE.md

Правила кодування (гілка v2-idf, ESP-IDF; Arduino-код у src/ — лише референс до фази F6):
- ESP-IDF v6.1, без Arduino; рішення — docs/adr/, план — docs/refactor-plan.md
- BLE-протокол — docs/shared/02_ble_contract_v2.md, зміни одночасно з Android
- C++17 без exceptions/RTTI, статичні таски й черги, heap лише для TLS/cJSON/NimBLE
- components/domain і components/protocol — без залежностей від IDF, покриті host-тестами (test/host)
- стан належить лише app_core; інші таски спілкуються з ним через черги
- жодних секретів у коді: конфіг у NVS, налаштовується з застосунку
- логи ESP_LOGx з тегами fs.<модуль>; без vTaskDelay-циклів очікування в обробниках подій
- explain every change in chat
