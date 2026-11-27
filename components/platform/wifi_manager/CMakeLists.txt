idf_component_register(SRCS "src/wifi_manager.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES domain
                       PRIV_REQUIRES esp_wifi esp_netif esp_event esp_timer)
