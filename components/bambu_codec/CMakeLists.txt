# Bambu MQTT JSON <-> domain structs (cJSON). No ESP-IDF APIs, host-tested.
set(bambu_codec_srcs src/bambu_codec.cpp)

if(ESP_PLATFORM)
  idf_component_register(SRCS ${bambu_codec_srcs}
                         INCLUDE_DIRS include
                         REQUIRES domain
                         PRIV_REQUIRES espressif__cjson)
else()
  add_library(bambu_codec STATIC ${bambu_codec_srcs})
  target_include_directories(bambu_codec PUBLIC include)
  target_link_libraries(bambu_codec PUBLIC domain PRIVATE cjson)
  target_compile_features(bambu_codec PUBLIC cxx_std_17)
endif()
