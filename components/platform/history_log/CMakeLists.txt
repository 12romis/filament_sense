idf_component_register(SRCS "src/history_log.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES history_ring protocol
                       PRIV_REQUIRES esp_partition)
