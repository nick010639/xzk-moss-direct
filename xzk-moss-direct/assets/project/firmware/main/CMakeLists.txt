idf_component_register(
    SRCS "main.c" "session.c" "stream.c" "moss.c" "play.c" "echo.c" "settings.c" "cjson/cJSON.c"
         "audio.c" "oled.cpp" "follow.cpp"
    INCLUDE_DIRS "." "cjson"
    PRIV_REQUIRES esp_driver_i2s esp_driver_i2c esp_driver_usb_serial_jtag esp_driver_gpio
        esp_driver_ledc esp_wifi esp_netif esp_event esp_timer nvs_flash lwip mbedtls tcp_transport
)
target_compile_definitions(${COMPONENT_LIB} PRIVATE CJSON_NESTING_LIMIT=24)
set_source_files_properties(echo.c PROPERTIES COMPILE_OPTIONS "-O3")
