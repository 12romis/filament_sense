idf_component_register(SRCS "src/ble_gateway.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES app_core sensor_service wifi_manager protocol history_log
                       PRIV_REQUIRES bt espressif__cjson esp_timer esp_app_format esp_hw_support esp_system)
