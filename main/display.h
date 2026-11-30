#pragma once
#include <stdint.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

/* Init LCD, touch, backlight PWM and the LVGL port task. */
esp_err_t display_init(void);

/* Backlight 0..100 % (0 = off). */
void display_set_brightness(uint8_t percent);
uint8_t display_get_brightness(void);

/* Shared I2C bus (touch, audio codec, IMU). NULL if init failed. */
i2c_master_bus_handle_t display_get_i2c_bus(void);

/* Touch correction in panel pixels (from the touch calibration). */
void display_touch_offset(int dx, int dy);
