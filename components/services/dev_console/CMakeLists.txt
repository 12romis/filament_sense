idf_component_register(SRCS "src/dev_console.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES config_store sensor_service domain app_core bluetti_client
                       PRIV_REQUIRES console esp_system esp_timer esp_hw_support)
