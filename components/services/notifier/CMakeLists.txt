idf_component_register(SRCS "src/notifier.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES domain
                       PRIV_REQUIRES esp_http_client mbedtls espressif__cjson)
