idf_component_register(SRCS "main.cpp"
                       REQUIRES domain protocol config_store sensor_service dev_console app_core
                                notifier bambu_client wifi_manager time_service ble_gateway bluetti_client history_log
                                nvs_flash esp_app_format spi_flash esp_driver_gpio)
