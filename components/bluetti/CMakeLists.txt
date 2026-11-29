# BLUETTI power station protocol (IoT V2): Modbus, AC50P register map, encrypted session.
# No ESP-IDF APIs: crypto goes through PSA (IDF mbedtls component / TF-PSA-Crypto on host).
set(bluetti_srcs src/modbus.cpp src/ac50p.cpp src/crypto_psa.cpp src/session.cpp)

if(ESP_PLATFORM)
  idf_component_register(SRCS ${bluetti_srcs}
                         INCLUDE_DIRS include
                         REQUIRES domain
                         PRIV_REQUIRES mbedtls)
else()
  add_library(bluetti STATIC ${bluetti_srcs})
  target_include_directories(bluetti PUBLIC include)
  target_link_libraries(bluetti PUBLIC domain PRIVATE tfpsacrypto)
  target_compile_features(bluetti PUBLIC cxx_std_17)
endif()
