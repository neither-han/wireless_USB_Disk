idf_component_register(SRCS "app_main.c" "policy.c" "volume.c" "files.c" "config.c" "media.c" "network.c" "server.c"
    EMBED_TXTFILES "${CMAKE_CURRENT_BINARY_DIR}/ap.html" "${CMAKE_CURRENT_BINARY_DIR}/sta.html" "${CMAKE_CURRENT_BINARY_DIR}/settings.html"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_driver_gpio esp_tinyusb tinyusb esp_driver_sdmmc sdmmc fatfs esp_wifi esp_http_server nvs_flash esp_timer mbedtls esp_netif esp_event esp_hw_support)
idf_build_get_property(python PYTHON)
file(GLOB pages CONFIGURE_DEPENDS "${PROJECT_DIR}/web/*")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${pages} "${PROJECT_DIR}/tools/pages.py" "${PROJECT_DIR}/tools/provision.py")
execute_process(COMMAND "${python}" "${PROJECT_DIR}/tools/pages.py" "${CMAKE_CURRENT_BINARY_DIR}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${python}" "${PROJECT_DIR}/tools/provision.py" --header "${CMAKE_CURRENT_BINARY_DIR}/provision.h"
                COMMAND_ERROR_IS_FATAL ANY)
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
