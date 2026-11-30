#include "clocksave.h"

#include <sys/time.h>
#include <time.h>
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_rtc_time.h"
#include "nvs.h"

static const char *TAG = "clock";

#define MAGIC          0xC10C7173u
#define VALID_EPOCH    1704067200LL          /* 2024-01-01: anything earlier is "not set" */
#define FLASH_EVERY_S  600                   /* save to flash every 10 minutes */

/* RTC memory survives restarts and crashes (not power loss) */
static RTC_NOINIT_ATTR struct {
    uint32_t magic;
    int64_t  epoch_us;      /* wall time at the moment of saving */
    uint64_t rtc_us;        /* RTC timer at the same moment */
    uint32_t trusted;       /* the saved time was exact */
    uint32_t check;
} s_rtc;

static volatile time_state_t s_state = TIME_NONE;
static int64_t s_last_flash;

static uint32_t check_of(void)
{
    return s_rtc.magic ^ (uint32_t)s_rtc.epoch_us ^ (uint32_t)(s_rtc.epoch_us >> 32) ^
           (uint32_t)s_rtc.rtc_us ^ (uint32_t)(s_rtc.rtc_us >> 32) ^ s_rtc.trusted ^ 0x5A5A5A5Au;
}

static int64_t now_us(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000000 + tv.tv_usec;
}

static void set_time_us(int64_t us)
{
    struct timeval tv = { .tv_sec = us / 1000000, .tv_usec = us % 1000000 };
    settimeofday(&tv, NULL);
}

static void save_flash(int64_t epoch_s)
{
    nvs_handle_t h;
    if (nvs_open("clock", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_i64(h, "last", epoch_s);
    nvs_commit(h);
    nvs_close(h);
}

time_state_t clocksave_boot(void)
{
    esp_reset_reason_t r = esp_reset_reason();
    bool power_lost = r == ESP_RST_POWERON || r == ESP_RST_BROWNOUT || r == ESP_RST_UNKNOWN;

    if (!power_lost && s_rtc.magic == MAGIC && s_rtc.check == check_of()) {
        uint64_t rtc = esp_rtc_get_time_us();
        if (rtc >= s_rtc.rtc_us) {
            set_time_us(s_rtc.epoch_us + (int64_t)(rtc - s_rtc.rtc_us));
            s_state = s_rtc.trusted ? TIME_EXACT : TIME_ESTIMATE;
            ESP_LOGI(TAG, "Time restored after restart (%s)", s_rtc.trusted ? "exact" : "estimate");
            return s_state;
        }
    }

    nvs_handle_t h;
    int64_t last = 0;
    if (nvs_open("clock", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i64(h, "last", &last);
        nvs_close(h);
    }
    if (last >= VALID_EPOCH) {
        set_time_us(last * 1000000);
        s_state = TIME_ESTIMATE;
        ESP_LOGI(TAG, "Time estimated from the last save (power was off)");
    }
    return s_state;
}

static void tick_cb(void *arg)
{
    int64_t us = now_us();
    if (us / 1000000 < VALID_EPOCH) return;

    /* RAM copy every second: survives restarts */
    s_rtc.magic = MAGIC;
    s_rtc.epoch_us = us;
    s_rtc.rtc_us = esp_rtc_get_time_us();
    s_rtc.trusted = clocksave_trusted();
    s_rtc.check = check_of();

    /* flash copy every 10 minutes, only when the time is right */
    if (clocksave_trusted() && us / 1000000 - s_last_flash >= FLASH_EVERY_S) {
        s_last_flash = us / 1000000;
        save_flash(s_last_flash);
    }
}

void clocksave_start(void)
{
    static esp_timer_handle_t t;
    const esp_timer_create_args_t a = { .callback = tick_cb, .name = "clocksave" };
    if (esp_timer_create(&a, &t) == ESP_OK) esp_timer_start_periodic(t, 1000000);
}

void clocksave_synced(void)
{
    s_state = TIME_SYNCED;
    s_last_flash = 0;               /* save right away */
}

void clocksave_flush(void)
{
    if (clocksave_trusted()) save_flash(now_us() / 1000000);
}

time_state_t clocksave_state(void) { return s_state; }
