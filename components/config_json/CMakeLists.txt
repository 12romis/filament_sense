# DeviceConfig <-> JSON (contract v2 §8). No ESP-IDF APIs, host-tested.
set(config_json_srcs src/config_json.cpp)

if(ESP_PLATFORM)
  idf_component_register(SRCS ${config_json_srcs}
                         INCLUDE_DIRS include
                         REQUIRES domain
                         PRIV_REQUIRES espressif__cjson)
else()
  add_library(config_json STATIC ${config_json_srcs})
  target_include_directories(config_json PUBLIC include)
  target_link_libraries(config_json PUBLIC domain PRIVATE cjson)
  target_compile_features(config_json PUBLIC cxx_std_17)
endif()
