# lcd-1.46 has its own board file (SPD2010 panel and touch); the others share
# board_amoled_1_64.c.
if(TABY_HARDWARE_TARGET STREQUAL "lcd-1.46")
    set(TABY_BOARD_SRC "board_lcd_1_46.c")
else()
    set(TABY_BOARD_SRC "board_amoled_1_64.c")
endif()

idf_component_register(
    SRCS
        "app_main.c"
        "${TABY_BOARD_SRC}"
        "dns_server.c"
        "taby_ble_transport.c"
        "taby_ble_commands.c"
        "taby_ble_payload.c"
        "taby_asset_store.c"
        "taby_animation_assets.c"
        "taby_build_info.c"
        "taby_display.c"
        "taby_eye_motion.c"
        "taby_season.c"
        "taby_season_store.c"
        "taby_dress.c"
        "taby_touch_start.c"
        "generated/taby_reusable_icons.c"
        "taby_http_server.c"
        "taby_identity.c"
        "taby_idle_eyes.c"
        "taby_line_reader.c"
        "taby_live_talk.cpp"
        "taby_mqtt.c"
        "taby_onboarding.c"
        "taby_power.c"
        "taby_power_button.c"
        "taby_reusable_preview.c"
        "taby_reusable_ui.c"
        "taby_runtime.c"
        "taby_state_machine.c"
        "taby_transport_prefs.c"
        "taby_transport_protocol.c"
        "taby_usb_serial.c"
        "taby_wifi.c"
    INCLUDE_DIRS "."
    REQUIRES bt driver esp_adc esp_event esp_http_server esp_lcd esp_netif esp_timer esp_wifi json lvgl mdns mqtt nvs_flash esp_lcd_sh8601 esp_lcd_spd2010 spiffs taby_character
    # The desktop notch's Rive character, which talks live (taby_live_talk).
    EMBED_FILES "taby-talk.riv" "christmas_dress.bin"
)
target_compile_options(${COMPONENT_LIB} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17>)

if(TABY_HARDWARE_TARGET STREQUAL "round-1.32")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE TABY_HARDWARE_ROUND_1_32=1)
    set(TABY_AMOLED_PACK_DIR "${CMAKE_CURRENT_LIST_DIR}/../../assets/round-1.32")
elseif(TABY_HARDWARE_TARGET STREQUAL "lcd-1.46")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE TABY_HARDWARE_LCD_1_46=1)
    set(TABY_AMOLED_PACK_DIR "${CMAKE_CURRENT_LIST_DIR}/../../assets/lcd-1.46")
else()
    set(TABY_AMOLED_PACK_DIR "${CMAKE_CURRENT_LIST_DIR}/../../assets/amoled-1.64")
endif()

if(EXISTS "${TABY_AMOLED_PACK_DIR}/manifest.json")
    spiffs_create_partition_image(assets "${TABY_AMOLED_PACK_DIR}" FLASH_IN_PROJECT)
else()
    message(FATAL_ERROR "Asset pack missing at ${TABY_AMOLED_PACK_DIR}; restore the assets directory from this repository")
endif()
