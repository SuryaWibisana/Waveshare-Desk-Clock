#include "alarm.h"
#include "esp_attr.h"
#include "radio.h"
#include "audio.h"
#include "settings.h"
#include "clocksave.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include <string.h>

static const char *TAG = "alarm";

static volatile bool   s_ringing;
static volatile bool   s_stop_req;
static volatile int    s_index = -1;
static volatile time_t s_snooze_until;
static volatile bool   s_test_req;

bool alarm_is_ringing(void)    { return s_ringing; }
int  alarm_ringing_index(void) { return s_index; }
time_t alarm_snooze_until(void){ return s_snooze_until; }
void alarm_test(void)          { s_test_req = true; }

void alarm_stop(void)
{
    s_snooze_until = 0;
    if (s_ringing) {
        s_stop_req = true;
        audio_abort();
    }
}

void alarm_snooze(void)
{
    if (!s_ringing) return;
    s_snooze_until = time(NULL) + SNOOZE_MIN * 60;
    s_stop_req = true;
    audio_abort();
}

bool alarm_any_enabled(void)
{
    const clock_settings_t *c = settings_ro();
    for (int i = 0; i < ALARM_COUNT; i++) if (c->alarms[i].en) return true;
    return s_snooze_until != 0;
}

time_t alarm_next(time_t now)
{
    const clock_settings_t *c = settings_ro();
    time_t best = 0;
    for (int i = 0; i < ALARM_COUNT; i++) {
        const alarm_cfg_t *a = &c->alarms[i];
        if (!a->en) continue;
        for (int d = 0; d < 8; d++) {
            struct tm tm;
            localtime_r(&now, &tm);
            tm.tm_mday += d;
            tm.tm_hour = a->hour;
            tm.tm_min = a->min;
            tm.tm_sec = 0;
            tm.tm_isdst = -1;
            time_t t = mktime(&tm);          /* normalises the date, fills tm_wday */
            if (t <= now) continue;
            if (a->days && !(a->days & (1 << tm.tm_wday))) continue;
            if (!best || t < best) best = t;
            break;
        }
    }
    return best;
}

static void ring(int idx)
{
    const clock_settings_t *c = settings_ro();
    int ai = idx >= 0 ? idx : 0;                 /* test rings with alarm 1's sound */
    int sound = c->alarms[ai].sound;
    char file[40];
    strlcpy(file, c->alarm_file[ai], sizeof(file));

    ESP_LOGI(TAG, "Ringing (alarm %d)", idx + 1);
    radio_stop();                                /* the alarm wins over the radio */
    s_index = idx;
    s_stop_req = false;
    s_ringing = true;
    int vol = c->volume < 50 ? 50 : c->volume;
    audio_alarm_ramp((c->gentle_mask >> ai) & 1, vol);
    time_t start = time(NULL);

    while (!s_stop_req && time(NULL) - start < ALARM_MAX_RING) {
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        audio_alarm_cycle(&tm, sound, file);
        for (int i = 0; i < 20 && !s_stop_req; i++) vTaskDelay(pdMS_TO_TICKS(100));   /* 2 s pause */
    }
    audio_alarm_ramp(false, 0);
    radio_stream_close();                        /* radio alarm sound */
    s_ringing = false;
    s_stop_req = false;
    ESP_LOGI(TAG, "Alarm %s", s_snooze_until ? "snoozed" : "stopped");
}

static void alarm_task(void *arg)
{
    int last_key[ALARM_COUNT];
    for (int i = 0; i < ALARM_COUNT; i++) last_key[i] = -1;

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(500));

        if (s_test_req) {
            s_test_req = false;
            ring(-1);
            continue;
        }

        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        if (!clocksave_trusted()) continue;      /* wait for the real time: no alarm at a guessed time */

        if (s_snooze_until && now >= s_snooze_until) {
            s_snooze_until = 0;
            ring(s_index);
            continue;
        }

        const clock_settings_t *c = settings_ro();
        int key = tm.tm_yday * 1440 + tm.tm_hour * 60 + tm.tm_min;
        for (int i = 0; i < ALARM_COUNT; i++) {
            const alarm_cfg_t *a = &c->alarms[i];
            if (!a->en || a->hour != tm.tm_hour || a->min != tm.tm_min || tm.tm_sec > 5) continue;
            if (last_key[i] == key) continue;
            if (a->days && !(a->days & (1 << tm.tm_wday))) continue;
            last_key[i] = key;
            if (a->days == 0) {          /* one-time alarm: disable after it fires */
                EXT_RAM_BSS_ATTR static clock_settings_t tmp;  /* too big for this task's stack */
                settings_get(&tmp);
                tmp.alarms[i].en = false;
                settings_set(&tmp);
            }
            ring(i);
            break;
        }
    }
}

void alarm_init(void)
{
    if (xTaskCreate(alarm_task, "alarm", 6144, NULL, 6, NULL) != pdPASS)   /* plays sounds too */
        ESP_LOGE(TAG, "alarm task: out of memory");
}
