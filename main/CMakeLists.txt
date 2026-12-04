idf_component_register(
    SRCS "main.c"
         "settings.c"
         "display.c"
         "ui.c"
         "weather_icons.c"
         "net.c"
         "web_server.c"
         "buttons.c"
         "power.c"
         "audio.c"
         "weather.c"
         "imu.c"
         "storage.c"
         "alarm.c"
         "font_big_104.c"
         "mp3_impl.c"
         "lv_mem_psram.c"
         "health.c"
         "mic.c"
         "clocksave.c" "radio.c" "worldtime.c" "eventlog.c" "update.c" "speech_lang.c"
    INCLUDE_DIRS "."
    REQUIRES nvs_flash esp_wifi esp_netif esp_event esp_http_server esp_http_client tcp_transport esp_timer
             esp_driver_gpio esp_driver_ledc esp_driver_spi esp_driver_i2c esp_driver_i2s
             esp_adc esp_lcd json lwip mbedtls fatfs sdmmc esp_driver_sdmmc app_update esp_app_format bootloader_support espcoredump esp_https_ota
    EMBED_TXTFILES "web/index.html"
    EMBED_FILES "assets/voice.pcm"
)

# LVGL calls these from its own library: make sure the linker keeps them
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u lv_mem_init" "-u lv_malloc_core" "-u lv_realloc_core"
                      "-u lv_free_core" "-u lv_mem_monitor_core" "-u lv_mem_test_core")

# third-party MP3 decoder: optimise for speed, don't fail on its warnings
set_source_files_properties(mp3_impl.c PROPERTIES COMPILE_OPTIONS "-O2;-Wno-error;-Wno-unused-function;-Wno-unused-variable")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)   # snprintf cutting text short is intended
