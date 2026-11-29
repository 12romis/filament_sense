idf_component_register(SRCS "src/app_core.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES domain protocol config_store history_log sensor_service notifier bambu_client bluetti_client wifi_manager time_service
                       PRIV_REQUIRES bambu_codec config_json protocol esp_timer)
