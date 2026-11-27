idf_component_register(SRCS "src/sensor_service.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES domain hx711 bme280 buttons status_led)
