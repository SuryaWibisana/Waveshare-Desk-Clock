#pragma once
/*
 * Pin map for the Waveshare ESP32-S3-Touch-LCD-1.54
 * (taken from Waveshare's own ESP-IDF demos for this board)
 */
#include "driver/gpio.h"
#include "driver/spi_master.h"

/* LCD: ST7789, 240x240, 4-wire SPI */
#define LCD_H_RES           240
#define LCD_V_RES           240
#define LCD_SPI_HOST        SPI3_HOST
#define LCD_PIXEL_CLK_HZ    (40 * 1000 * 1000)
#define LCD_DRAW_BUF_LINES  40

#define PIN_LCD_SCLK        GPIO_NUM_38
#define PIN_LCD_MOSI        GPIO_NUM_39
#define PIN_LCD_RST         GPIO_NUM_40
#define PIN_LCD_DC          GPIO_NUM_45
#define PIN_LCD_CS          GPIO_NUM_21
#define PIN_LCD_BL          GPIO_NUM_46   /* active high, PWM dimmable */

/* Touch: CST816 on I2C0 (shared bus with IMU / codec) */
#define TOUCH_I2C_PORT      0
#define PIN_I2C_SCL         GPIO_NUM_41
#define PIN_I2C_SDA         GPIO_NUM_42
#define PIN_TOUCH_INT       GPIO_NUM_48
#define PIN_TOUCH_RST       GPIO_NUM_47

/* Buttons (all active low): MINUS (left) / PWR (middle) / PLUS (right) */
#define PIN_BTN_MINUS       GPIO_NUM_0    /* also BOOT */
#define PIN_BTN_PLUS        GPIO_NUM_4
#define PIN_BTN_PWR         GPIO_NUM_5

/* Audio: ES8311 codec (I2C 0x18 on the shared bus) + NS4150B amplifier */
#define PIN_I2S_MCLK        GPIO_NUM_8
#define PIN_I2S_BCLK        GPIO_NUM_9
#define PIN_I2S_LRCK        GPIO_NUM_10
#define PIN_I2S_DOUT        GPIO_NUM_12   /* ESP -> codec (DSDIN) */
#define PIN_I2S_DIN         GPIO_NUM_11   /* codec -> ESP (ASDOUT), unused */
#define PIN_PA_CTRL         GPIO_NUM_7

/* Power */
#define PIN_BAT_HOLD        GPIO_NUM_2    /* must be driven high to stay on from battery */
#define PIN_CHARGING        GPIO_NUM_3    /* low = charging */
#define PIN_BAT_ADC         GPIO_NUM_1
