/*
 * ESP32 Desk Clock for the Waveshare ESP32-S3-Touch-LCD-1.54
 *  - NTP-synced time with timezone / DST
 *  - Web dashboard for all settings (http://deskclock.local or the device IP)
 *  - Setup hotspot when no Wi-Fi is configured
 *  - Status bar with battery, weather page, spoken time announcements
 *  - Auto-rotation (QMI8658), network info page, custom chime from microSD
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_lvgl_port.h"

#include "board.h"
#include "settings.h"
#include "display.h"
#include "ui.h"
#include "power.h"
#include "audio.h"
#include "weather.h"
#include "imu.h"
#include "storage.h"
#include "alarm.h"
#include "esp_ota_ops.h"
#include "health.h"
#include "clocksave.h"
#include "radio.h"
#include "eventlog.h"
#include "update.h"
#include "mic.h"
#include "esp_heap_caps.h"
#include "net.h"
#include "web_server.h"
#include "buttons.h"

static const char *TAG = "main";

static void power_hold(void)
{
    /* Keep the board powered when running from the Li-ion battery. */
    const gpio_config_t io = {
        .pin_bit_mask = 1ULL << PIN_BAT_HOLD,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&io);
    gpio_set_level(PIN_BAT_HOLD, 1);
}

void app_main(void)
{
    power_release_holds();  /* after a USB "power off" (deep sleep) */
    power_hold();

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    settings_init();
    clocksave_boot();      /* time from before a restart (exact) or power-off (estimate) */
    elog_init();           /* device log (kept across restarts / crashes) */
    bool safe = health_boot();

    /* 1. essentials first, so the dashboard (and firmware update) always works */
    power_init();
    ESP_ERROR_CHECK(display_init());
    if (lvgl_port_lock(0)) {
        ui_init();
        lvgl_port_unlock();
    }
    net_init();
    web_server_start();
    buttons_init();
    health_start();
    clocksave_start();

    /* 2. optional features: each one switches itself off if it can't start */
    if (safe) {
        ESP_LOGE(TAG, "Safe mode: sound, alarms, sensors, SD card and weather are off");
    } else {
        storage_init();    /* microSD */
        imu_init();        /* I2C bus from display_init() */
        audio_init();      /* same I2C bus */
        mic_init();        /* needs audio_init() */
        alarm_init();
        weather_init();
        radio_init();
        update_init();
    }
    ESP_LOGI(TAG, "Internal RAM free %u KB", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));

    ESP_LOGI(TAG, "Desk clock running");
}
