set(WEBUI_GZ "${CMAKE_CURRENT_LIST_DIR}/../../../webui/dist/index.html.gz")
set(WEBUI_ICON "${CMAKE_CURRENT_LIST_DIR}/../../../webui/assets/apple-touch-icon.png")

if(EXISTS "${WEBUI_GZ}")
    set(WWW_FILE "${CMAKE_CURRENT_BINARY_DIR}/index.html.gz")
    configure_file("${WEBUI_GZ}" "${WWW_FILE}" COPYONLY)
    set(WWW_GZIP 1)
else()
    message(WARNING "webui/dist/index.html.gz not found: embedding placeholder page. Build webui/ first.")
    set(WWW_FILE "${CMAKE_CURRENT_BINARY_DIR}/index.html.gz")
    configure_file("${CMAKE_CURRENT_LIST_DIR}/www_placeholder.html" "${WWW_FILE}" COPYONLY)
    set(WWW_GZIP 0)
endif()

idf_component_register(
    SRCS main.c settings.c history.c board.c board_zoneflow.c net.c http.c mqtt.c weather.c display.c font5x7.c qrcodegen.c temp.c flow.c soil.c link.c link_broker.c
    INCLUDE_DIRS "."
    REQUIRES core json nvs_flash esp_wifi esp_netif esp_event esp_http_server esp_http_client
             esp-tls mqtt app_update esp_timer esp_driver_gpio esp_driver_i2c esp_driver_gptimer esp_adc
             esp_lcd mbedtls lwip pthread
    EMBED_FILES "${WWW_FILE}" "${WEBUI_ICON}")

target_compile_definitions(${COMPONENT_LIB} PRIVATE WWW_GZIP=${WWW_GZIP})
set_source_files_properties(qrcodegen.c PROPERTIES COMPILE_OPTIONS "-Wno-sign-compare")  # vendored, MIT (Project Nayuki)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-format-truncation)
