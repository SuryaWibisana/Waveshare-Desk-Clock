#pragma once
#include "esp_err.h"

/*
 * GET  /                -> dashboard (web/index.html)
 * GET  /api/status      -> live device status
 * GET  /api/settings    -> current settings (Wi-Fi password never returned)
 * POST /api/settings    -> partial update, JSON body
 * GET  /api/scan        -> nearby Wi-Fi networks
 * POST /api/reboot      -> restart
 * POST /api/test_sound  -> announce the time now
 * POST /api/ota         -> firmware update (raw build/desk_clock.bin)
 * POST /api/alarm?do=test|stop|snooze
 * POST /api/imu_cal     -> store current orientation as upright, enable auto-rotate
 */
#include <stdbool.h>

esp_err_t web_server_start(void);
bool web_server_running(void);
