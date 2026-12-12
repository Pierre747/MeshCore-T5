cmake_minimum_required(VERSION 3.12.4)
project(lvgl C CXX)

# Set the correct FreeRTOS port for your system (e.g., Posix for WSL)
set(FREERTOS_PORT GCC_POSIX CACHE STRING "Port for FreeRTOS on Posix environment")

set(LVGL_PRO_PROJECT_DIR
    ""
    CACHE PATH "Path to LVGL Pro Project folder")

option(USE_FREERTOS "Enable FreeRTOS" OFF) # Turn this on to enable FreeRTOS

# Since GCC 15, "= {0}" on a local union clears only its first member (the
# rest keeps stack garbage); older GCC and Clang cleared it all. Keep the old
# behaviour everywhere (LVGL included) when the compiler knows the option.
include(CheckCCompilerFlag)
check_c_compiler_flag(-fzero-init-padding-bits=all MESHCORE_HAS_ZERO_INIT_PADDING)
if(MESHCORE_HAS_ZERO_INIT_PADDING)
    add_compile_options($<$<COMPILE_LANGUAGE:C>:-fzero-init-padding-bits=all>)
endif()

set(MESHCORE_SIMULATOR_ZOOM "1.0" CACHE STRING "SDL window scale (logical resolution stays 1280x720)")
set_property(CACHE MESHCORE_SIMULATOR_ZOOM PROPERTY STRINGS 1.0 0.75 0.5)
if(NOT MESHCORE_SIMULATOR_ZOOM MATCHES "^(1\\.0|0\\.75|0\\.5)$")
    message(FATAL_ERROR "MESHCORE_SIMULATOR_ZOOM must be 1.0, 0.75 or 0.5")
endif()

if(USE_FREERTOS)
    message(STATUS "FreeRTOS is enabled")

    # FreeRTOS integration when USE_FREERTOS is enabled
    add_library(freertos_config INTERFACE)
    target_include_directories(freertos_config SYSTEM INTERFACE ${PROJECT_SOURCE_DIR}/config)
    target_compile_definitions(freertos_config INTERFACE projCOVERAGE_TEST=0)

    # Add FreeRTOS as a subdirectory
    add_subdirectory(FreeRTOS)

    # FreeRTOS-specific include directories
    include_directories(${PROJECT_SOURCE_DIR}/FreeRTOS/include)
    include_directories(${PROJECT_SOURCE_DIR}/FreeRTOS/portable/ThirdParty/GCC/Posix)
    include_directories(${PROJECT_SOURCE_DIR}/config)

    # Add FreeRTOS sources
    file(GLOB FREERTOS_SOURCES
        "${PROJECT_SOURCE_DIR}/FreeRTOS/*.c"
        "${PROJECT_SOURCE_DIR}/FreeRTOS/portable/MemMang/heap_4.c"
        "${PROJECT_SOURCE_DIR}/FreeRTOS/portable/ThirdParty/GCC/Posix/*.c"
    )
else()
    message(STATUS "FreeRTOS is disabled")
    set(FREERTOS_SOURCES "")  # No FreeRTOS sources if FreeRTOS is disabled
endif()

# Main include files of the project
include_directories(${PROJECT_SOURCE_DIR}/main/inc)

# Define options for LVGL with default values (OFF)
option(LV_USE_DRAW_SDL "Use SDL draw unit" OFF)
option(LV_USE_LIBPNG "Use libpng to decode PNG" OFF)
option(LV_USE_LIBJPEG_TURBO "Use libjpeg turbo to decode JPEG" OFF)
option(LV_USE_FFMPEG "Use libffmpeg to display video using lv_ffmpeg" OFF)
option(LV_USE_FREETYPE "Use freetype library" OFF)

# Set C and C++ standards
set(CMAKE_C_STANDARD 99)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Set the output path for the executable
set(EXECUTABLE_OUTPUT_PATH ${PROJECT_SOURCE_DIR}/bin)

# Find and include SDL2 library
find_package(SDL2 REQUIRED)

# Add compile definitions based on the selected options
add_compile_definitions($<$<BOOL:${LV_USE_DRAW_SDL}>:LV_USE_DRAW_SDL=1>)
add_compile_definitions($<$<BOOL:${LV_USE_LIBPNG}>:LV_USE_LIBPNG=1>)
add_compile_definitions($<$<BOOL:${LV_USE_LIBJPEG_TURBO}>:LV_USE_LIBJPEG_TURBO=1>)
add_compile_definitions($<$<BOOL:${LV_USE_FFMPEG}>:LV_USE_FFMPEG=1>)

# Add LVGL subdirectory
add_subdirectory(lvgl)
target_include_directories(lvgl PUBLIC ${PROJECT_SOURCE_DIR} ${SDL2_INCLUDE_DIRS})

set(MAIN_SOURCES src/mouse_cursor_icon.c src/hal/hal.c)
set(MAIN_LIBS lvgl lvgl::examples lvgl::demos lvgl::thorvg ${SDL2_LIBRARIES})

# Create the main executable, depending on the FreeRTOS option
if(USE_FREERTOS)
    list(APPEND MAIN_SOURCES src/freertos_main.c src/freertos/freertos_posix_port.c ${FREERTOS_SOURCES})
    list(APPEND MAIN_LIBS freertos_config freertos_kernel)
else()
    list(APPEND MAIN_SOURCES src/main.c src/simulator.c src/simulator_input.c src/simulator_keys.c)
endif()


if(NOT MSVC)
    list(APPEND MAIN_LIBS m pthread)
endif()

# Custom target to run the executable
add_custom_target(run
    COMMAND $<TARGET_FILE:main>
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    DEPENDS main
    VERBATIM
)

# Conditionally include and link SDL2_image if LV_USE_DRAW_SDL is enabled
if(LV_USE_DRAW_SDL)
    set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CMAKE_SOURCE_DIR}/cmake")
    find_package(SDL2_image REQUIRED)
    target_include_directories(lvgl PUBLIC ${SDL2_IMAGE_INCLUDE_DIRS})
    list(APPEND MAIN_LIBS ${SDL2_IMAGE_LIBRARIES})
endif()

# Conditionally include and link libpng if LV_USE_LIBPNG is enabled
if(LV_USE_LIBPNG)
    find_package(PNG REQUIRED)
    target_include_directories(lvgl PUBLIC ${PNG_INCLUDE_DIRS})
    list(APPEND MAIN_LIBS ${PNG_LIBRARIES})
endif()

# Conditionally include and link libjpeg-turbo if LV_USE_LIBJPEG_TURBO is enabled
if(LV_USE_LIBJPEG_TURBO)
    find_package(JPEG REQUIRED)
    target_include_directories(lvgl PUBLIC ${JPEG_INCLUDE_DIRS})
    list(APPEND MAIN_LIBS ${JPEG_LIBRARIES})
endif()

# Conditionally include and link FFmpeg libraries if LV_USE_FFMPEG is enabled
if(LV_USE_FFMPEG)
    list(APPEND MAIN_LIBS avformat avcodec avutil swscale z)
endif()

# Conditionally include and link FreeType if LV_USE_FREETYPE is enabled
if(LV_USE_FREETYPE)
    find_package(Freetype REQUIRED)
    target_include_directories(lvgl PUBLIC ${FREETYPE_INCLUDE_DIRS})
    list(APPEND MAIN_LIBS ${FREETYPE_LIBRARIES})
endif()

if(LVGL_PRO_PROJECT_DIR)
  if(EXISTS "${LVGL_PRO_PROJECT_DIR}/CMakeLists.txt")
    add_subdirectory(${LVGL_PRO_PROJECT_DIR} ui)
    list(APPEND MAIN_LIBS lib-ui)

    target_compile_definitions(lib-ui PUBLIC LV_LVGL_H_INCLUDE_SIMPLE)
    target_include_directories(lib-ui PUBLIC
      ${LVGL_PRO_PROJECT_DIR}  # local headers like ui.h, generated files, etc.
      ${CMAKE_SOURCE_DIR}/lvgl # include "lvgl.h" works
    )
    message(STATUS "LVGL Pro Project enabled from: ${LVGL_PRO_PROJECT_DIR}")
  else()
    message(
      WARNING
        "LVGL_PRO_PROJECT_DIR specified but no CMakeLists.txt found at: ${LVGL_PRO_PROJECT_DIR}"
    )
  endif()
endif()

add_executable(main ${MAIN_SOURCES})
# Application state and simulation provider: plain C, independent of LVGL.
add_library(meshcore_app STATIC src/app/meshcore_model.c src/app/meshcore_sim.c src/app/meshcore_channel.c
    src/app/meshcore_sha256.c src/app/meshcore_random.c src/app/meshcore_geo.c src/app/meshcore_geo_filter.c src/app/meshcore_radio_presets.c src/app/meshcore_touch.c src/app/meshcore_packet.c src/app/meshcore_tiles.c
    src/app/meshcore_png.c src/app/meshcore_storage.c src/app/meshcore_seen.c src/app/meshcore_sound.c src/app/meshcore_basemap.c src/app/meshcore_clock.c
    src/app/meshcore_tile_cache.c src/app/meshcore_tile_job.c src/app/meshcore_map_config.c src/app/meshcore_keys.c
    src/app/meshcore_http.c src/app/meshcore_tile_fetch.c src/app/meshcore_wifi.c src/app/meshcore_wifi_file.c src/app/meshcore_keys_file.c src/app/meshcore_net_probe.c
    src/app/meshcore_tile_memory.c src/app/meshcore_trace.c src/app/meshcore_prefs.c src/app/meshcore_mesh_auto.c src/app/meshcore_update.c
    src/app/meshcore_iplocate.c
    src/app/meshcore_bt.c src/app/meshcore_logbook.c src/app/meshcore_backup.c
    src/app/meshcore_nmea.c src/app/meshcore_gps.c src/app/meshcore_companion.c src/app/meshcore_battery.c
    src/app/meshcore_qr_reader.c)
# quirc (third party, ISC): QR codes of the camera scanner.
add_library(quirc STATIC third_party/quirc/decode.c third_party/quirc/identify.c third_party/quirc/quirc.c
    third_party/quirc/version_db.c)
target_include_directories(quirc PUBLIC ${PROJECT_SOURCE_DIR}/third_party/quirc)
target_compile_definitions(quirc PRIVATE QUIRC_FLOAT_TYPE=float QUIRC_USE_TGMATH)
find_package(Threads REQUIRED)
target_link_libraries(meshcore_app PUBLIC m Threads::Threads quirc)
target_include_directories(meshcore_app PUBLIC ${PROJECT_SOURCE_DIR}/src)
# Simulator HTTPS transport (OpenSSL): real tiles on the computer's connection.
find_package(OpenSSL)
if(OPENSSL_FOUND)
    add_library(meshcore_net_posix STATIC src/platform/posix/meshcore_http_openssl.c)
    target_link_libraries(meshcore_net_posix PUBLIC meshcore_app OpenSSL::SSL OpenSSL::Crypto)
    target_compile_definitions(meshcore_net_posix PUBLIC MESHCORE_HAVE_OPENSSL=1)
    if(NOT MSVC)
        target_compile_options(meshcore_net_posix PRIVATE -Wall -Wextra -Wpedantic)
    endif()
else()
    message(STATUS "OpenSSL not found: the simulator runs without Internet (test answers only)")
endif()
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(meshcore_app PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_library(meshcore_ui STATIC
    src/ui/meshcore_workspace.c src/ui/meshcore_chrome.c src/ui/meshcore_motion.c src/ui/meshcore_home.c src/ui/meshcore_navigation.c src/ui/meshcore_typography.c
    src/ui/meshcore_radar.c src/ui/meshcore_map.c src/ui/meshcore_tile_jpeg.c src/ui/meshcore_settings.c src/ui/meshcore_map_settings.c src/ui/meshcore_wifi_settings.c src/ui/meshcore_connectivity.c src/ui/meshcore_notify.c src/ui/meshcore_emoji.c src/ui/emoji/meshcore_emoji_data.c src/ui/meshcore_ui_common.c src/ui/meshcore_input.c src/ui/meshcore_overlay.c src/ui/meshcore_field.c src/ui/meshcore_clipboard.c src/ui/meshcore_map_acquire.c src/ui/meshcore_map_draw.c src/ui/meshcore_map_reticle.c src/ui/meshcore_map_nodes.c src/ui/meshcore_form.c src/ui/meshcore_options_icons.c src/ui/meshcore_gps_link.c src/ui/meshcore_device.c src/ui/meshcore_screensaver.c src/ui/meshcore_device_settings.c src/ui/meshcore_mesh_settings.c src/ui/meshcore_mesh_options.c
    src/ui/meshcore_statusbar.c src/ui/meshcore_sim_driver.c src/ui/meshcore_messages.c src/ui/meshcore_contacts.c
    src/ui/meshcore_keyboard.c src/ui/meshcore_share.c src/ui/meshcore_scanner.c src/ui/meshcore_node_sheet.c src/ui/meshcore_channel_sheet.c
    src/ui/fonts/meshcore_display_32.c src/ui/fonts/meshcore_display_24.c
    src/ui/fonts/meshcore_text_24.c src/ui/fonts/meshcore_menu_22.c src/ui/fonts/meshcore_menu_14.c
    src/ui/fonts/meshcore_hero_52.c src/ui/fonts/meshcore_brand_20.c
    src/ui/fonts/meshcore_mono_11.c src/ui/fonts/meshcore_mono_15.c
    src/ui/fonts/meshcore_mono_9.c src/ui/fonts/meshcore_value_35.c
    src/ui/fonts/meshcore_clock_220.c src/ui/fonts/meshcore_clock_96.c)
target_link_libraries(meshcore_ui PUBLIC lvgl meshcore_app)
target_include_directories(meshcore_ui PUBLIC ${PROJECT_SOURCE_DIR}/src)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(meshcore_ui PRIVATE -Wall -Wextra -Wpedantic)
endif()
list(APPEND MAIN_LIBS meshcore_ui)
if(TARGET meshcore_net_posix)
    list(APPEND MAIN_LIBS meshcore_net_posix)
    # Map probe: one real tile with your own key, step by step (docs/MAPS.md).
    add_executable(core5_map_probe tools/maps/core5_map_probe.c)
    target_link_libraries(core5_map_probe PRIVATE meshcore_net_posix m pthread)
    target_include_directories(core5_map_probe PRIVATE ${PROJECT_SOURCE_DIR}/src)
    set_target_properties(core5_map_probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_SOURCE_DIR}/bin")
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(core5_map_probe PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()
target_compile_definitions(main PRIVATE LV_CONF_INCLUDE_SIMPLE)
target_compile_definitions(main PRIVATE MESHCORE_SIMULATOR_ZOOM=${MESHCORE_SIMULATOR_ZOOM})
target_link_libraries(main ${MAIN_LIBS})
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(main PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING AND NOT USE_FREERTOS)
    add_executable(capture_vector_v3 tests/capture_vector_v3.c src/simulator.c src/simulator_input.c src/hal/hal.c src/mouse_cursor_icon.c)
    target_link_libraries(capture_vector_v3 PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(capture_vector_v3 PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_executable(test_meshcore_model tests/test_meshcore_model.c)
    target_link_libraries(test_meshcore_model PRIVATE meshcore_app)
    set_target_properties(test_meshcore_model PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_model COMMAND test_meshcore_model)
    add_executable(test_meshcore_companion tests/test_meshcore_companion.c)
    target_link_libraries(test_meshcore_companion PRIVATE meshcore_app)
    set_target_properties(test_meshcore_companion PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_companion COMMAND test_meshcore_companion)
    add_executable(test_meshcore_battery tests/test_meshcore_battery.c)
    target_link_libraries(test_meshcore_battery PRIVATE meshcore_app)
    set_target_properties(test_meshcore_battery PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_battery COMMAND test_meshcore_battery)
    add_executable(test_meshcore_geo tests/test_meshcore_geo.c)
    target_link_libraries(test_meshcore_geo PRIVATE meshcore_app)
    set_target_properties(test_meshcore_geo PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_geo COMMAND test_meshcore_geo)
    add_executable(test_meshcore_radio_presets tests/test_meshcore_radio_presets.c)
    target_link_libraries(test_meshcore_radio_presets PRIVATE meshcore_app)
    set_target_properties(test_meshcore_radio_presets PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    target_compile_options(test_meshcore_radio_presets PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME meshcore_radio_presets COMMAND test_meshcore_radio_presets)
    add_executable(test_meshcore_touch tests/test_meshcore_touch.c)
    target_link_libraries(test_meshcore_touch PRIVATE meshcore_app)
    set_target_properties(test_meshcore_touch PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    target_compile_options(test_meshcore_touch PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME meshcore_touch COMMAND test_meshcore_touch)
    add_executable(test_meshcore_keys_file tests/test_meshcore_keys_file.c)
    target_link_libraries(test_meshcore_keys_file PRIVATE meshcore_app)
    set_target_properties(test_meshcore_keys_file PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    target_compile_options(test_meshcore_keys_file PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME meshcore_keys_file COMMAND test_meshcore_keys_file)
    add_executable(test_meshcore_packet tests/test_meshcore_packet.c)
    target_link_libraries(test_meshcore_packet PRIVATE meshcore_app)
    set_target_properties(test_meshcore_packet PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    target_compile_options(test_meshcore_packet PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME meshcore_packet COMMAND test_meshcore_packet)
    add_executable(test_meshcore_geo_filter tests/test_meshcore_geo_filter.c)
    target_link_libraries(test_meshcore_geo_filter PRIVATE meshcore_app m)
    set_target_properties(test_meshcore_geo_filter PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    target_compile_options(test_meshcore_geo_filter PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME meshcore_geo_filter COMMAND test_meshcore_geo_filter)
    add_executable(test_meshcore_keys tests/test_meshcore_keys.c)
    target_link_libraries(test_meshcore_keys PRIVATE meshcore_app)
    set_target_properties(test_meshcore_keys PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    target_compile_options(test_meshcore_keys PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME meshcore_keys COMMAND test_meshcore_keys)
    add_executable(test_meshcore_options tests/test_meshcore_options.c)
    target_link_libraries(test_meshcore_options PRIVATE meshcore_app)
    set_target_properties(test_meshcore_options PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    target_compile_options(test_meshcore_options PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME meshcore_options COMMAND test_meshcore_options)

    add_executable(test_meshcore_nmea tests/test_meshcore_nmea.c)
    target_link_libraries(test_meshcore_nmea PRIVATE meshcore_app m)
    set_target_properties(test_meshcore_nmea PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    target_compile_options(test_meshcore_nmea PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME meshcore_nmea COMMAND test_meshcore_nmea)
    add_executable(test_meshcore_update tests/test_meshcore_update.c)
    target_link_libraries(test_meshcore_update PRIVATE meshcore_app)
    set_target_properties(test_meshcore_update PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    target_compile_options(test_meshcore_update PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME meshcore_update COMMAND test_meshcore_update)
    add_executable(test_meshcore_iplocate tests/test_meshcore_iplocate.c)
    target_link_libraries(test_meshcore_iplocate PRIVATE meshcore_app)
    set_target_properties(test_meshcore_iplocate PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    target_compile_options(test_meshcore_iplocate PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME meshcore_iplocate COMMAND test_meshcore_iplocate)
    add_executable(test_meshcore_sound tests/test_meshcore_sound.c)
    target_link_libraries(test_meshcore_sound PRIVATE meshcore_app m)
    set_target_properties(test_meshcore_sound PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    target_compile_options(test_meshcore_sound PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME meshcore_sound COMMAND test_meshcore_sound)
    add_executable(test_meshcore_mesh_auto tests/test_meshcore_mesh_auto.c)
    target_link_libraries(test_meshcore_mesh_auto PRIVATE meshcore_app)
    set_target_properties(test_meshcore_mesh_auto PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    target_compile_options(test_meshcore_mesh_auto PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME meshcore_mesh_auto COMMAND test_meshcore_mesh_auto)
    add_executable(test_meshcore_wifi tests/test_meshcore_wifi.c)
    target_link_libraries(test_meshcore_wifi PRIVATE meshcore_app)
    set_target_properties(test_meshcore_wifi PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    target_compile_options(test_meshcore_wifi PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME meshcore_wifi COMMAND test_meshcore_wifi)
    add_executable(test_meshcore_wifi_file tests/test_meshcore_wifi_file.c)
    target_link_libraries(test_meshcore_wifi_file PRIVATE meshcore_app)
    set_target_properties(test_meshcore_wifi_file PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    target_compile_options(test_meshcore_wifi_file PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME meshcore_wifi_file COMMAND test_meshcore_wifi_file)
    add_executable(test_meshcore_qr_reader tests/test_meshcore_qr_reader.c)
    target_link_libraries(test_meshcore_qr_reader PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(test_meshcore_qr_reader PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_qr_reader COMMAND test_meshcore_qr_reader)
    find_package(ZLIB)
    if(ZLIB_FOUND) # zlib only makes the test PNG files; the firmware decodes without it
        add_executable(test_meshcore_tiles tests/test_meshcore_tiles.c)
        target_link_libraries(test_meshcore_tiles PRIVATE meshcore_app ZLIB::ZLIB)
        set_target_properties(test_meshcore_tiles PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
        target_compile_options(test_meshcore_tiles PRIVATE -Wall -Wextra -Wpedantic)
        add_test(NAME meshcore_tiles COMMAND test_meshcore_tiles)
        set_tests_properties(meshcore_tiles PROPERTIES TIMEOUT 60)
        add_executable(test_meshcore_fetch tests/test_meshcore_fetch.c)
        target_link_libraries(test_meshcore_fetch PRIVATE meshcore_app ZLIB::ZLIB)
        set_target_properties(test_meshcore_fetch PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
        target_compile_options(test_meshcore_fetch PRIVATE -Wall -Wextra -Wpedantic)
        add_test(NAME meshcore_fetch COMMAND test_meshcore_fetch)
        set_tests_properties(meshcore_fetch PROPERTIES TIMEOUT 60)
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(OPENSSL_FOUND AND Python3_EXECUTABLE)
            add_executable(test_http_openssl tests/test_http_openssl.c)
            target_link_libraries(test_http_openssl PRIVATE meshcore_net_posix)
            set_target_properties(test_http_openssl PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
            add_test(NAME http_openssl COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tests/http_tls_check.py $<TARGET_FILE:test_http_openssl>)
            set_tests_properties(http_openssl PROPERTIES TIMEOUT 120)
        endif()
    endif()
    set_tests_properties(meshcore_model PROPERTIES TIMEOUT 30)
    add_executable(test_meshcore_statusbar tests/test_meshcore_statusbar.c)
    target_link_libraries(test_meshcore_statusbar PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(test_meshcore_statusbar PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_statusbar COMMAND test_meshcore_statusbar)
    set_tests_properties(meshcore_statusbar PROPERTIES TIMEOUT 30)
    add_executable(test_meshcore_workspace tests/test_meshcore_workspace.c)
    target_link_libraries(test_meshcore_workspace PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(test_meshcore_workspace PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_workspace COMMAND test_meshcore_workspace)
    set_tests_properties(meshcore_workspace PROPERTIES TIMEOUT 30)
    add_executable(test_meshcore_motion tests/test_meshcore_motion.c)
    target_link_libraries(test_meshcore_motion PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(test_meshcore_motion PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_motion COMMAND test_meshcore_motion)
    set_tests_properties(meshcore_motion PROPERTIES TIMEOUT 30)
    add_executable(test_meshcore_home tests/test_meshcore_home.c)
    target_link_libraries(test_meshcore_home PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(test_meshcore_home PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_home COMMAND test_meshcore_home)
    set_tests_properties(meshcore_home PROPERTIES TIMEOUT 30)
    add_executable(test_meshcore_contacts tests/test_meshcore_contacts.c)
    target_link_libraries(test_meshcore_contacts PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(test_meshcore_contacts PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_contacts COMMAND test_meshcore_contacts)
    add_executable(test_meshcore_settings tests/test_meshcore_settings.c)
    target_link_libraries(test_meshcore_settings PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(test_meshcore_settings PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_settings COMMAND test_meshcore_settings)

    add_executable(test_meshcore_notify tests/test_meshcore_notify.c)
    target_link_libraries(test_meshcore_notify PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(test_meshcore_notify PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_notify COMMAND test_meshcore_notify)
    add_executable(test_meshcore_emoji tests/test_meshcore_emoji.c)
    target_link_libraries(test_meshcore_emoji PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(test_meshcore_emoji PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_emoji COMMAND test_meshcore_emoji)

    add_executable(test_meshcore_device_ui tests/test_meshcore_device_ui.c)
    target_link_libraries(test_meshcore_device_ui PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(test_meshcore_device_ui PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_device_ui COMMAND test_meshcore_device_ui)
    add_executable(test_meshcore_map tests/test_meshcore_map.c)
    target_link_libraries(test_meshcore_map PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(test_meshcore_map PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_map COMMAND test_meshcore_map)
    if(ZLIB_FOUND)
        # End to end without a microSD card: provider answer -> pixels on screen.
        add_executable(test_map_pipeline tests/test_map_pipeline.c)
        target_link_libraries(test_map_pipeline PRIVATE meshcore_ui ZLIB::ZLIB ${SDL2_LIBRARIES} m pthread)
        set_target_properties(test_map_pipeline PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
        add_test(NAME map_pipeline COMMAND test_map_pipeline)
        set_tests_properties(map_pipeline PROPERTIES TIMEOUT 120)
    endif()

    add_executable(test_meshcore_messages tests/test_meshcore_messages.c)
    target_link_libraries(test_meshcore_messages PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(test_meshcore_messages PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_messages COMMAND test_meshcore_messages)

    # Not a test: rendering cost of each page (tools/render_profile.c).
    add_executable(render_profile tools/render_profile.c)
    target_link_libraries(render_profile PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(render_profile PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tools")
    add_executable(test_meshcore_navigation tests/test_meshcore_navigation.c)
    target_link_libraries(test_meshcore_navigation PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(test_meshcore_navigation PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_navigation COMMAND test_meshcore_navigation)
    set_tests_properties(meshcore_navigation PROPERTIES TIMEOUT 90) # five pages at several sizes; slow under sanitizers
    add_executable(test_meshcore_radar tests/test_meshcore_radar.c)
    target_link_libraries(test_meshcore_radar PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(test_meshcore_radar PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_radar COMMAND test_meshcore_radar)
    set_tests_properties(meshcore_radar PROPERTIES TIMEOUT 30)
    add_executable(test_meshcore_typography tests/test_meshcore_typography.c)
    target_link_libraries(test_meshcore_typography PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(test_meshcore_typography PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME meshcore_typography COMMAND test_meshcore_typography)
    set_tests_properties(meshcore_typography PROPERTIES TIMEOUT 30)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME utf8_nfc COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tests/check_utf8_nfc.py)
        # Map tile files written by tools/maps (needs Pillow, optional).
        execute_process(COMMAND ${Python3_EXECUTABLE} -c "import PIL" RESULT_VARIABLE MESHCORE_NO_PIL
                        OUTPUT_QUIET ERROR_QUIET)
        if(MESHCORE_NO_PIL EQUAL 0)
            add_test(NAME maps_tile_codec COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/maps/tile_codec.py --selftest)
            add_test(NAME maps_core5_pack COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/maps/core5_pack.py --selftest)
        endif()
    endif()
    add_executable(test_simulator_keys tests/test_simulator_keys.c src/simulator_keys.c)
    target_include_directories(test_simulator_keys PRIVATE ${PROJECT_SOURCE_DIR}/src)
    target_link_libraries(test_simulator_keys PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(test_simulator_keys PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME simulator_keys COMMAND test_simulator_keys)
    set_tests_properties(simulator_keys PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy")

    add_executable(test_interactions tests/test_interactions.c src/simulator.c src/simulator_input.c src/hal/hal.c src/mouse_cursor_icon.c)
    target_link_libraries(test_interactions PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(test_interactions PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    # Real SDL mouse, wheel and key events on every page; each resolution and
    # window zoom in its own process.
    foreach(config "1280;720;1" "1280;720;0.75" "1280;720;0.5" "320;480;1" "320;480;0.75" "320;480;0.5"
                   "1024;576;1") # interface scale 125 % (0.9.0)
        list(GET config 0 w)
        list(GET config 1 h)
        list(GET config 2 z)
        add_test(NAME interactions_${w}x${h}_z${z} COMMAND test_interactions ${w} ${h} ${z})
        set_tests_properties(interactions_${w}x${h}_z${z} PROPERTIES TIMEOUT 180
            ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software")
    endforeach()

    add_executable(test_simulator tests/test_simulator.c src/simulator.c src/simulator_input.c src/hal/hal.c src/mouse_cursor_icon.c)
    target_link_libraries(test_simulator PRIVATE meshcore_ui ${SDL2_LIBRARIES} m pthread)
    set_target_properties(test_simulator PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    add_test(NAME simulator_sdl COMMAND test_simulator)
    set_tests_properties(simulator_sdl PROPERTIES TIMEOUT 120
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software")
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(capture_vector_v3 PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(test_meshcore_model PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(test_meshcore_geo PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(test_meshcore_statusbar PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(test_meshcore_workspace PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(test_meshcore_motion PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(test_simulator PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(test_interactions PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(test_simulator_keys PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(test_meshcore_home PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(test_meshcore_navigation PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(test_meshcore_messages PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(test_meshcore_contacts PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(test_meshcore_settings PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(test_meshcore_device_ui PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(test_meshcore_map PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(test_meshcore_typography PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(test_meshcore_radar PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()

# On Windows, GUI applications do not show a console by default,
# which hides log output. This ensures a console is available for logging.
if (WIN32)
    if (MSVC)
        target_link_options(main PRIVATE "/SUBSYSTEM:CONSOLE")
    else()
        target_link_options(main PRIVATE "-mconsole")
    endif()
endif()

# Apply additional compile options if the build type is Debug
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    message(STATUS "Debug mode enabled")

    target_compile_options(lvgl PRIVATE
        -pedantic-errors
        -Wall
        -Wclobbered
        -Wdeprecated
        -Wdouble-promotion
        -Wempty-body
        -Wextra
        -Wformat-security
        -Wmaybe-uninitialized
        # -Wmissing-prototypes
        -Wpointer-arith
        -Wmultichar
        -Wno-pedantic # ignored for now, we convert functions to pointers for properties table.
        -Wreturn-type
        -Wshadow
        -Wshift-negative-value
        -Wsizeof-pointer-memaccess
        -Wtype-limits
        -Wundef
        -Wuninitialized
        -Wunreachable-code
        -Wfloat-conversion
        -Wstrict-aliasing
    )

if (ASAN)
    message(STATUS "AddressSanitizer enabled")

    # Add AddressSanitizer flags
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fsanitize=address -fno-omit-frame-pointer")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -fsanitize=address -fno-omit-frame-pointer")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -fsanitize=address")
    set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -fsanitize=address")
else()
    message(STATUS "AddressSanitizer disabled")
endif()
endif()
