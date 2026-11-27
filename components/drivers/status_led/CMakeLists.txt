idf_component_register(SRCS "src/status_led.cpp" "src/led_pattern.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_driver_gpio)
