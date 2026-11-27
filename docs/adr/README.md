# Architecture Decision Records

Формат — спрощений MADR: контекст, рішення, розглянуті варіанти, наслідки. Статус: `Proposed` → `Accepted` → (`Superseded by NNNN`).

| # | Рішення | Статус |
|---|---|---|
| [0001](0001-esp-idf-without-arduino.md) | ESP-IDF v6.1 без Arduino, збірка через VS Code extension | Accepted |
| [0002](0002-cpp-static-memory.md) | C++17 без exceptions/RTTI, статичні таски | Accepted |
| [0003](0003-pure-domain-layer.md) | Доменний шар без залежностей від IDF, host-тести | Accepted |
| [0004](0004-single-state-owner.md) | Один власник стану (`app_core`), обмін повідомленнями | Accepted |
| [0005](0005-spool-delta-accounting.md) | Облік котушки — дельта від свіжого baseline, core необов'язкова | Accepted |
| [0006](0006-ble-protocol-v2.md) | BLE-протокол v2 без зворотної сумісності | Accepted |
| [0007](0007-on-device-history.md) | Історія на пристрої в кільцевому буфері flash | Accepted |
| [0008](0008-config-in-nvs-via-app.md) | Конфіг у NVS, налаштування лише через застосунок/консоль | Accepted |
