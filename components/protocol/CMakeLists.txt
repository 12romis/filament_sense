# BLE contract v2 codecs (docs/shared/02_ble_contract_v2.md). Pure C++17.
set(protocol_srcs src/evt_frame.cpp src/history_record.cpp src/power_codec.cpp src/state_codec.cpp)

if(ESP_PLATFORM)
  idf_component_register(SRCS ${protocol_srcs} INCLUDE_DIRS include)
else()
  add_library(protocol STATIC ${protocol_srcs})
  target_include_directories(protocol PUBLIC include)
  target_compile_features(protocol PUBLIC cxx_std_17)
endif()
