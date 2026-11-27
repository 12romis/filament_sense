idf_component_register(SRCS "src/bme280.cpp" "src/bme280_compensation.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_driver_gpio
                       PRIV_REQUIRES esp_driver_i2c)
