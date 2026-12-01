#include <stdio.h>
#include <string.h>
#include "health.h"
#include "esp_attr.h"
#include "power.h"
#include "board.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_sleep.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "display.h"
#include "clocksave.h"
#include "radio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

static const char *TAG = "power";

#define DIVIDER   3.0f        /* on-board resistor divider (from Waveshare BSP) */

static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;
static volatile float s_volt;
static volatile bool  s_charging;
static volatile bool  s_full;
static volatile bool  s_on_batt;
EXT_RAM_BSS_ATTR static float s_hist[BAT_HIST];
static int   s_hist_n, s_hist_pos;

/* Li-ion open-circuit voltage -> percent (rough, under light load) */
static float volt_to_pctf(float v)
{
    static const float tab[][2] = {
        {3.30f, 0}, {3.50f, 5}, {3.60f, 12}, {3.68f, 25}, {3.74f, 40},
        {3.80f, 55}, {3.87f, 68}, {3.95f, 80}, {4.05f, 90}, {4.15f, 100},
    };
    const int n = sizeof(tab) / sizeof(tab[0]);
    if (v <= tab[0][0]) return 0;
    if (v >= tab[n - 1][0]) return 100;
    for (int i = 1; i < n; i++) {
        if (v < tab[i][0]) {
            float f = (v - tab[i - 1][0]) / (tab[i][0] - tab[i - 1][0]);
            return tab[i - 1][1] + f * (tab[i][1] - tab[i - 1][1]);
        }
    }
    return 100;
}
static int volt_to_pct(float v) { return (int)(volt_to_pctf(v) + 0.5f); }

/* ---- time-left / time-to-full estimate ----
   Percent samples every 30 s since the last change between "on battery" and
   "charging"; a least-squares line through them gives %/minute. At least
   20 minutes of data are needed before an estimate is shown. */
#define SEG_MAX   240                      /* 2 h window */
#define SEG_MIN   30                       /* 15 min before the first estimate */
#define SEG_MAGIC 0xBA77E7A1u
/* kept in PSRAM across restarts (updates, crashes), so an estimate doesn't start over */
typedef struct { uint32_t magic; int n, pos, mode; float v[SEG_MAX]; uint32_t check; } seg_t;
#if CONFIG_SPIRAM_ALLOW_NOINIT_SEG_EXTERNAL_MEMORY
static EXT_RAM_NOINIT_ATTR seg_t s_seg;
#else
EXT_RAM_BSS_ATTR static seg_t s_seg;
#endif
#define s_seg_n    s_seg.n
#define s_seg_pos  s_seg.pos
#define s_seg_mode s_seg.mode
static volatile int s_eta_min = -1, s_full_min = -1, s_eta_wait = -1;
static uint32_t seg_check(void) { return s_seg.magic ^ (uint32_t)(s_seg.n * 7 + s_seg.pos * 131 + s_seg.mode * 3001); }

static void eta_sample(int mode, float pct)
{
    if (mode != s_seg_mode) { s_seg_mode = mode; s_seg_n = 0; s_seg_pos = 0; }
    s_eta_min = s_full_min = -1;
    s_eta_wait = -1;
    if (!mode) { s_seg.check = seg_check(); return; }
    s_seg.v[s_seg_pos] = pct;
    s_seg_pos = (s_seg_pos + 1) % SEG_MAX;
    if (s_seg_n < SEG_MAX) s_seg_n++;
    s_seg.check = seg_check();
    if (s_seg_n < SEG_MIN) { s_eta_wait = (SEG_MIN - s_seg_n + 1) / 2; return; }   /* minutes still needed */

    /* regression over the samples, x in minutes */
    int start = (s_seg_pos - s_seg_n + SEG_MAX) % SEG_MAX;
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (int i = 0; i < s_seg_n; i++) {
        double x = i * 0.5, y = s_seg.v[(start + i) % SEG_MAX];
        sx += x; sy += y; sxx += x * x; sxy += x * y;
    }
    double n = s_seg_n, den = n * sxx - sx * sx;
    if (den <= 0) return;
    double slope = (n * sxy - sx * sy) / den;          /* % per minute */

    if (mode == 1) {
        if (slope > -0.005) return;                     /* too flat to tell */
        double m = pct / -slope;
        s_eta_min = m > 99 * 60 ? 99 * 60 : (int)m;
    } else {
        /* While charging, the charger lifts the voltage, so the percent from the
           voltage runs ahead of the real charge: only "almost full" is reliable. */
        if (pct >= 99.5f) s_full_min = 10;
    }
}

static float read_volt(void)
{
    int sum = 0, cnt = 0;
    for (int i = 0; i < 16; i++) {
        int raw, mv;
        if (adc_oneshot_read(s_adc, ADC_CHANNEL_0, &raw) != ESP_OK) continue;
        if (s_cali && adc_cali_raw_to_voltage(s_cali, raw, &mv) == ESP_OK) {
            sum += mv;
        } else {
            sum += raw * 3100 / 4095;
        }
        cnt++;
    }
    return cnt ? (sum / (float)cnt) / 1000.0f * DIVIDER : 0;
}

static void power_task(void *arg)
{
    s_volt = read_volt();
    bool was_charging = false;
    while (1) {
        bool chg = gpio_get_level(PIN_CHARGING) == 0;
        float v = read_volt();
        s_volt = s_volt * 0.8f + v * 0.2f;          /* smooth out Wi-Fi load spikes */

        /* charger stopped while voltage is at the top -> full */
        if (was_charging && !chg && s_volt >= 4.1f) s_full = true;
        if (chg || s_volt < 4.05f) s_full = false;
        was_charging = chg;
        s_charging = chg;

        /* No USB-detect pin on this board: on USB the charger holds the cell at
           ~4.2 V, so "not charging and below 4.1 V" means running on battery. */
        s_on_batt = !chg && !s_full && s_volt < 4.1f;

        static int ticks;
        if (ticks++ % 15 == 0) {                 /* every 30 s */
            s_hist[s_hist_pos] = s_volt;
            s_hist_pos = (s_hist_pos + 1) % BAT_HIST;
            if (s_hist_n < BAT_HIST) s_hist_n++;
            eta_sample(s_on_batt ? 1 : chg ? 2 : 0, volt_to_pctf(s_volt));
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

void power_init(void)
{
    const gpio_config_t io = {
        .pin_bit_mask = 1ULL << PIN_CHARGING,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&io);

    /* continue the battery estimate after a restart, start over after power-on */
    esp_reset_reason_t rr = esp_reset_reason();
    if (rr == ESP_RST_POWERON || rr == ESP_RST_BROWNOUT || s_seg.magic != SEG_MAGIC || s_seg.check != seg_check() ||
        s_seg.n < 0 || s_seg.n > SEG_MAX || s_seg.pos < 0 || s_seg.pos >= SEG_MAX) {
        memset(&s_seg, 0, sizeof(s_seg));
        s_seg.magic = SEG_MAGIC;
        s_seg.check = seg_check();
    }

    adc_oneshot_unit_init_cfg_t ucfg = { .unit_id = ADC_UNIT_1 };   /* GPIO1 = ADC1 ch0 */
    if (adc_oneshot_new_unit(&ucfg, &s_adc) != ESP_OK) {
        ESP_LOGE(TAG, "ADC init failed");
        return;
    }
    adc_oneshot_chan_cfg_t ccfg = { .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT };
    adc_oneshot_config_channel(s_adc, ADC_CHANNEL_0, &ccfg);

    adc_cali_curve_fitting_config_t cal = {
        .unit_id = ADC_UNIT_1, .chan = ADC_CHANNEL_0,
        .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    if (adc_cali_create_scheme_curve_fitting(&cal, &s_cali) != ESP_OK) s_cali = NULL;

    if (xTaskCreateWithCaps(power_task, "power", 3072, NULL, 2, NULL, MALLOC_CAP_SPIRAM) != pdPASS)   /* PSRAM stack */
        ESP_LOGE(TAG, "power task: out of memory");
}

void power_get(battery_t *out)
{
    out->voltage = s_volt;
    out->charging = s_charging;
    out->percent = volt_to_pct(s_volt);
    out->on_battery = s_on_batt;
    out->full = s_full;
    out->eta_min = s_on_batt ? s_eta_min : -1;
    out->full_min = s_charging ? s_full_min : -1;
    out->eta_wait = s_on_batt ? s_eta_wait : -1;
}

int power_history(float *out, int max)
{
    int n = s_hist_n < max ? s_hist_n : max;
    int start = (s_hist_pos - n + BAT_HIST) % BAT_HIST;
    for (int i = 0; i < n; i++) out[i] = s_hist[(start + i) % BAT_HIST];
    return n;
}

static void fmt_dur(int m, char *buf, int len, const char *pre, const char *post)
{
    if (m < 60)       snprintf(buf, len, "%s%d min%s", pre, m < 5 ? 5 : (m + 4) / 5 * 5, post);
    else if (m < 600) snprintf(buf, len, "%s%d h %02d min%s", pre, m / 60, m % 60 / 10 * 10, post);
    else              snprintf(buf, len, "%s%d h%s", pre, (m + 30) / 60, post);
}

void power_eta_text(const battery_t *b, char *buf, int len)
{
    buf[0] = 0;
    if (b->on_battery && b->eta_min >= 0) fmt_dur(b->eta_min, buf, len, "~", " left");
    else if (b->charging && b->full_min >= 0) snprintf(buf, len, "almost full");
}

/* Switch off. On battery: release the power latch, the board loses power.
   On USB the board can't cut its own power, so it sleeps instead (screen,
   sound and Wi-Fi off) until PWR is pressed - that looks and works like off. */
void power_shutdown(void)
{
    health_user_restart("Shut down");
    radio_stop();
    clocksave_flush();                       /* remember the time for next power-on */
    display_set_brightness(0);
    gpio_set_level(PIN_PA_CTRL, 0);          /* amplifier off */
    gpio_set_level(PIN_BAT_HOLD, 0);         /* on battery: power is gone after this */
    vTaskDelay(pdMS_TO_TICKS(500));

    /* still running: USB power. Wait until PWR is released, then deep sleep. */
    for (int i = 0; i < 300 && gpio_get_level(PIN_BTN_PWR) == 0; i++) vTaskDelay(pdMS_TO_TICKS(20));
    vTaskDelay(pdMS_TO_TICKS(200));

    /* keep the backlight, amplifier and power latch low while asleep
       (unplugging USB then really switches the clock off) */
    gpio_set_level(PIN_LCD_BL, 0);
    gpio_hold_en(PIN_LCD_BL);
    gpio_hold_en(PIN_PA_CTRL);
    gpio_hold_en(PIN_BAT_HOLD);
    gpio_deep_sleep_hold_en();

    rtc_gpio_pullup_en(PIN_BTN_PWR);
    rtc_gpio_pulldown_dis(PIN_BTN_PWR);
    esp_sleep_enable_ext0_wakeup(PIN_BTN_PWR, 0);   /* PWR pressed = wake up (a fresh start) */
    esp_deep_sleep_start();
}

/* undo the sleep pin holds after waking from a USB "power off" */
void power_release_holds(void)
{
    gpio_hold_dis(PIN_LCD_BL);
    gpio_hold_dis(PIN_PA_CTRL);
    gpio_hold_dis(PIN_BAT_HOLD);
    gpio_deep_sleep_hold_dis();
    if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0) rtc_gpio_deinit(PIN_BTN_PWR);
}
