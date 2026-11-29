idf_component_register(SRCS "src/bluetti_client.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES bluetti domain
                       PRIV_REQUIRES bt)
