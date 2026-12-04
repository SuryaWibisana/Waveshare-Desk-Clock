#include "display.h"
#include "board.h"

#include "esp_log.h"
#include "esp_check.h"
#include "driver/ledc.h"
#include "driver/i2c_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch_cst816s.h"
#include "esp_lvgl_port.h"

static const char *TAG = "display";

#define BL_LEDC_TIMER    LEDC_TIMER_0
#define BL_LEDC_CHANNEL  LEDC_CHANNEL_0
#define BL_LEDC_RES      LEDC_TIMER_10_BIT
#define BL_LEDC_FREQ_HZ  5000

static esp_lcd_panel_io_handle_t s_lcd_io;
static esp_lcd_panel_handle_t    s_lcd_panel;
static esp_lcd_touch_handle_t    s_touch;
static i2c_master_bus_handle_t   s_i2c_bus;
static lv_display_t             *s_disp;
static uint8_t                   s_brightness;

static void backlight_init(void)
{
    const ledc_timer_config_t tcfg = {
        .speed_mode      = LEDC_LOW_SPEED_MODE,
        .duty_resolution = BL_LEDC_RES,
        .timer_num       = BL_LEDC_TIMER,
        .freq_hz         = BL_LEDC_FREQ_HZ,
        .clk_cfg         = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&tcfg));

    const ledc_channel_config_t ccfg = {
        .gpio_num   = PIN_LCD_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel    = BL_LEDC_CHANNEL,
        .timer_sel  = BL_LEDC_TIMER,
        .duty       = 0,
        .hpoint     = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&ccfg));
}

void display_set_brightness(uint8_t percent)
{
    if (percent > 100) percent = 100;
    s_brightness = percent;
    uint32_t duty = ((1u << 10) - 1) * percent / 100;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, BL_LEDC_CHANNEL, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, BL_LEDC_CHANNEL);
}

i2c_master_bus_handle_t display_get_i2c_bus(void)
{
    return s_i2c_bus;
}

uint8_t display_get_brightness(void)
{
    return s_brightness;
}

static esp_err_t lcd_init(void)
{
    const spi_bus_config_t buscfg = {
        .sclk_io_num     = PIN_LCD_SCLK,
        .mosi_io_num     = PIN_LCD_MOSI,
        .miso_io_num     = GPIO_NUM_NC,
        .quadwp_io_num   = GPIO_NUM_NC,
        .quadhd_io_num   = GPIO_NUM_NC,
        .max_transfer_sz = LCD_H_RES * LCD_DRAW_BUF_LINES * sizeof(uint16_t),
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(LCD_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO), TAG, "SPI init");

    const esp_lcd_panel_io_spi_config_t io_cfg = {
        .dc_gpio_num       = PIN_LCD_DC,
        .cs_gpio_num       = PIN_LCD_CS,
        .pclk_hz           = LCD_PIXEL_CLK_HZ,
        .lcd_cmd_bits      = 8,
        .lcd_param_bits    = 8,
        .spi_mode          = 0,
        .trans_queue_depth = 10,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_SPI_HOST, &io_cfg, &s_lcd_io),
                        TAG, "panel IO");

    const esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = PIN_LCD_RST,
        .rgb_ele_order  = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7789(s_lcd_io, &panel_cfg, &s_lcd_panel), TAG, "ST7789");

    esp_lcd_panel_reset(s_lcd_panel);
    esp_lcd_panel_init(s_lcd_panel);
    esp_lcd_panel_invert_color(s_lcd_panel, true);   /* this panel needs inversion */
    esp_lcd_panel_disp_on_off(s_lcd_panel, true);
    return ESP_OK;
}

static void touch_init(void)
{
    i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = TOUCH_I2C_PORT,
        .scl_io_num = PIN_I2C_SCL,
        .sda_io_num = PIN_I2C_SDA,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = 1,
    };
    if (i2c_new_master_bus(&bus_cfg, &s_i2c_bus) != ESP_OK) {
        ESP_LOGW(TAG, "I2C bus init failed, running without touch");
        return;
    }

    esp_lcd_panel_io_handle_t tio = NULL;
    esp_lcd_panel_io_i2c_config_t tio_cfg = {
        .dev_addr = ESP_LCD_TOUCH_IO_I2C_CST816S_ADDRESS,
        .control_phase_bytes = 1,
        .dc_bit_offset = 0,
        .lcd_cmd_bits = 8,
        .flags.disable_control_phase = 1,
        .scl_speed_hz = 400 * 1000,
    };
    if (esp_lcd_new_panel_io_i2c(s_i2c_bus, &tio_cfg, &tio) != ESP_OK) {
        ESP_LOGW(TAG, "Touch IO init failed");
        return;
    }

    esp_lcd_touch_config_t tp_cfg = {
        .x_max = LCD_H_RES,
        .y_max = LCD_V_RES,
        .rst_gpio_num = PIN_TOUCH_RST,
        .int_gpio_num = PIN_TOUCH_INT,
    };
    if (esp_lcd_touch_new_i2c_cst816s(tio, &tp_cfg, &s_touch) != ESP_OK) {
        ESP_LOGW(TAG, "CST816 not found (non-touch board?)");
        s_touch = NULL;
    }
}

/*
 * The ST7789 has 240x320 pixels of memory but the panel shows only 240x240.
 * When rotation mirrors the row order, the visible window moves by 80 rows,
 * so compensate with a gap. (esp_lvgl_port has already set swap/mirror.)
 */
/* Touch correction: the offset is added to the raw touch point (before LVGL
   rotates it), so it stays right whichever way the clock is turned. */
static lv_indev_read_cb_t s_touch_orig;
static volatile int s_tdx, s_tdy;

static void touch_read_wrap(lv_indev_t *in, lv_indev_data_t *d)
{
    s_touch_orig(in, d);
    if (d->state == LV_INDEV_STATE_PRESSED && (s_tdx || s_tdy)) {
        int x = d->point.x + s_tdx, y = d->point.y + s_tdy;
        d->point.x = x < 0 ? 0 : x > LCD_H_RES - 1 ? LCD_H_RES - 1 : x;
        d->point.y = y < 0 ? 0 : y > LCD_V_RES - 1 ? LCD_V_RES - 1 : y;
    }
}

void display_touch_offset(int dx, int dy) { s_tdx = dx; s_tdy = dy; }

static void rotation_changed_cb(lv_event_t *e)
{
    int x_gap = 0, y_gap = 0;
    switch (lv_display_get_rotation(s_disp)) {
    case LV_DISPLAY_ROTATION_90:  x_gap = 80; break;   /* swap + mirror_y */
    case LV_DISPLAY_ROTATION_180: y_gap = 80; break;   /* mirror_x + mirror_y */
    default: break;                                    /* 0 and 270: no row mirror */
    }
    esp_lcd_panel_set_gap(s_lcd_panel, x_gap, y_gap);
    lv_obj_invalidate(lv_screen_active());
}

esp_err_t display_init(void)
{
    backlight_init();
    ESP_RETURN_ON_ERROR(lcd_init(), TAG, "LCD");
    touch_init();

    const lvgl_port_cfg_t lvgl_cfg = {
        .task_priority     = 4,
        .task_stack        = 10 * 1024,
        .task_affinity     = 1,          /* own core: Wi-Fi and audio run on core 0 */
        .task_max_sleep_ms = 500,
        .timer_period_ms   = 5,
    };
    ESP_RETURN_ON_ERROR(lvgl_port_init(&lvgl_cfg), TAG, "LVGL port");

    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle     = s_lcd_io,
        .panel_handle  = s_lcd_panel,
        .buffer_size   = LCD_H_RES * LCD_DRAW_BUF_LINES,
        .double_buffer = true,
        .hres          = LCD_H_RES,
        .vres          = LCD_V_RES,
        .monochrome    = false,
        .color_format  = LV_COLOR_FORMAT_RGB565,
        .rotation = {
            .swap_xy  = false,
            .mirror_x = false,
            .mirror_y = false,
        },
        .flags = {
            .buff_dma   = true,
            .swap_bytes = true,
        },
    };
    s_disp = lvgl_port_add_disp(&disp_cfg);
    ESP_RETURN_ON_FALSE(s_disp, ESP_FAIL, TAG, "add display");

    /* registered after esp_lvgl_port's own handler, so it runs after it */
    lv_display_add_event_cb(s_disp, rotation_changed_cb, LV_EVENT_RESOLUTION_CHANGED, NULL);

    if (s_touch) {
        const lvgl_port_touch_cfg_t touch_cfg = {
            .disp   = s_disp,
            .handle = s_touch,
        };
        lv_indev_t *in = lvgl_port_add_touch(&touch_cfg);
        if (in) {
            s_touch_orig = lv_indev_get_read_cb(in);
            lv_indev_set_read_cb(in, touch_read_wrap);
        }
    }

    ESP_LOGI(TAG, "Display ready (touch: %s)", s_touch ? "yes" : "no");
    return ESP_OK;
}
