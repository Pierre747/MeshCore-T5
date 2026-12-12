set(repo ${CMAKE_CURRENT_LIST_DIR}/../..)
# The application and its screens, shared with the simulator (same sources).
file(GLOB core5_app ${repo}/src/app/*.c)
file(GLOB core5_ui ${repo}/src/ui/*.c ${repo}/src/ui/fonts/*.c ${repo}/src/ui/emoji/*.c)

# Board drivers: from the IDF component manager (main/idf_component.yml).
# Offline builds (IDF_COMPONENT_MANAGER=0) give them as EXTRA_COMPONENT_DIRS
# under their plain names instead (docs/FIRMWARE_TAB5.md).
if("$ENV{IDF_COMPONENT_MANAGER}" STREQUAL "0")
    set(board_drivers esp_lcd_ili9881c esp_lcd_st7123 esp_lcd_touch esp_lcd_touch_gt911 esp_lcd_touch_st7123
        esp_io_expander esp_io_expander_pi4ioe5v6408 esp_wifi_remote esp_hosted
        esp_video esp_cam_sensor esp_ipa esp_sccb_intf)
endif()

idf_component_register(
    SRCS tab5_main.c tab5_board.c tab5_display.c tab5_gps.c tab5_mesh.c tab5_power.c tab5_wifi.c tab5_secrets.c tab5_lv_mem.c tab5_romlog.c tab5_camera.c tab5_audio.c
         ${core5_app} ${core5_ui}
         # Network of the Tab5 (Wi-Fi backend, HTTPS transport); the encrypted
         # key store (meshcore_keys_nvs.c) waits for the eFuse decision.
         ${repo}/src/platform/esp32/meshcore_wifi_esp.c ${repo}/src/platform/esp32/meshcore_http_esp.c
         # QR codes of the camera scanner (third party, ISC)
         ${repo}/third_party/quirc/decode.c ${repo}/third_party/quirc/identify.c ${repo}/third_party/quirc/quirc.c
         ${repo}/third_party/quirc/version_db.c
    INCLUDE_DIRS . ${repo} ${repo}/src ${repo}/third_party/quirc
    PRIV_REQUIRES lvgl esp_lcd esp_driver_i2c esp_driver_ledc esp_driver_gpio esp_driver_uart esp_driver_sdmmc
                  sdmmc fatfs vfs esp_timer esp_psram esp_mm esp_driver_ppa esp_driver_i2s efuse pthread
                  esp_wifi esp_netif esp_event nvs_flash lwip hal esp_video esp_cam_sensor esp_http_client esp-tls mbedtls ${board_drivers})

# One tile download at a time on the Tab5 (src/app/meshcore_tile_fetch.h).
target_compile_definitions(${COMPONENT_LIB} PRIVATE MESHCORE_FETCH_WORKERS=1)

# The shared sources are C99 like the simulator; warnings as there.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)

# LVGL calls its allocator (tab5_lv_mem.c) from liblvgl.a, linked after this
# component: keep that object file in.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u lv_mem_init")

# ESP-Hosted 3.0.9+ parks the C6 reset line HIGH, which holds the Tab5's C6 in
# reset (its GPIO15 is inverted). tab5_wifi.c replaces that reset at link time.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=eh_host_port_reset_slave")

# quirc, as Espressif builds it (floats, tgmath); its own warnings are not ours.
set_source_files_properties(${repo}/third_party/quirc/decode.c ${repo}/third_party/quirc/identify.c
    ${repo}/third_party/quirc/quirc.c ${repo}/third_party/quirc/version_db.c
    PROPERTIES COMPILE_DEFINITIONS "QUIRC_FLOAT_TYPE=float;QUIRC_USE_TGMATH" COMPILE_OPTIONS "-w")
