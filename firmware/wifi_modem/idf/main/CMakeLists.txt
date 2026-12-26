idf_component_register(SRCS "main.cpp" "proxy.cpp" "image.cpp" "net.cpp" "wifi.cpp" "ble.cpp" "tls.cpp"
                       INCLUDE_DIRS "."
                       REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_driver_uart lwip esp_timer esp_rom bt esp-tls mbedtls)
if(BENCH)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE BENCH=1)
endif()
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-function -Wno-missing-field-initializers)
# proxy.cpp steers the Mac's web requests: PPP hands every packet to ip4_input(), which we wrap
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=ip4_input")
