idf_component_register(SRCS "src/bambu_client.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES domain
                       PRIV_REQUIRES bambu_codec espressif__mqtt esp_hw_support)
