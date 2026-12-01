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

static volatile int64_t s_hint_until;

bool alarm_shake_hint(void) { return s_ringing && s_hint_until > (int64_t)time(NULL); }

void alarm_stop_force(void)
{
    s_snooze_until = 0;
    if (s_ringing) {
        s_stop_req = true;
        audio_abort();
    }
}

void alarm_shaken(void) { alarm_stop_force(); }

void alarm_stop(void)
{
    if (s_ringing && settings_ro()->shake_stop) {   /* pick it up and shake it */
        s_hint_until = time(NULL) + 4;
        return;
    }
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

/* Easter Sunday (Gregorian), as day-of-year offset helper */
static void easter(int y, int *mon, int *day)
{
    int a = y % 19, b = y / 100, c = y % 100, d = b / 4, e = b % 4, f = (b + 8) / 25, g = (b - f + 1) / 3;
    int h = (19 * a + b - d - g + 15) % 30, i = c / 4, k = c % 4, l = (32 + 2 * e + 2 * i - h - k) % 7;
    int m = (a + 11 * h + 22 * l) / 451;
    *mon = (h + l - 7 * m + 114) / 31;
    *day = (h + l - 7 * m + 114) % 31 + 1;
}

bool alarm_is_holiday(const struct tm *tm)
{
    static const uint8_t fixed[][2] = { { 1, 1 }, { 3, 15 }, { 5, 1 }, { 8, 20 }, { 10, 23 }, { 11, 1 }, { 12, 24 }, { 12, 25 }, { 12, 26 } };
    int m = tm->tm_mon + 1, d = tm->tm_mday;
    for (size_t i = 0; i < sizeof(fixed) / 2; i++) if (fixed[i][0] == m && fixed[i][1] == d) return true;
    int em, ed;
    easter(tm->tm_year + 1900, &em, &ed);
    struct tm e = { .tm_year = tm->tm_year, .tm_mon = em - 1, .tm_mday = ed, .tm_hour = 12 };
    time_t es = mktime(&e);
    struct tm t2 = *tm;
    t2.tm_hour = 12; t2.tm_min = t2.tm_sec = 0; t2.tm_isdst = -1;
    long diff = (long)((mktime(&t2) - es + 43200) / 86400);   /* days from Easter Sunday */
    return diff == -2 || diff == 1 || diff == 50;             /* Good Friday, Easter Monday, Whit Monday */
}

/* would alarm a ring at this moment (weekday + holiday rule)? */
static bool rings_on(const alarm_cfg_t *a, int i, const struct tm *tm)
{
    if (a->days && !(a->days & (1 << tm->tm_wday))) return false;
    if (a->days && ((settings_ro()->holiday_mask >> i) & 1) && alarm_is_holiday(tm)) return false;
    return true;
}

int alarm_next_index(time_t now, time_t *when)
{
    const clock_settings_t *c = settings_ro();
    time_t best = 0;
    int bi = -1;
    for (int i = 0; i < ALARM_COUNT; i++) {
        const alarm_cfg_t *a = &c->alarms[i];
        if (!a->en) continue;
        int skip = (c->skip_mask >> i) & 1;
        for (int d = 0; d < 15; d++) {
            struct tm tm;
            localtime_r(&now, &tm);
            tm.tm_mday += d;
            tm.tm_hour = a->hour;
            tm.tm_min = a->min;
            tm.tm_sec = 0;
            tm.tm_isdst = -1;
            time_t t = mktime(&tm);
            if (t <= now || !rings_on(a, i, &tm)) continue;
            if (skip) { skip = 0; if (!a->days) break; continue; }   /* this one is skipped */
            if (!best || t < best) { best = t; bi = i; }
            break;
        }
    }
    if (when) *when = best;
    return bi;
}

void alarm_skip_toggle(void)
{
    EXT_RAM_BSS_ATTR static clock_settings_t c;
    settings_get(&c);
    if (c.skip_mask) c.skip_mask = 0;                  /* undo */
    else {
        int i = alarm_next_index(time(NULL), NULL);
        if (i < 0) return;
        c.skip_mask = 1 << i;
    }
    settings_set(&c);
}

time_t alarm_next(time_t now)
{
    time_t t;
    alarm_next_index(now, &t);
    return t;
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
    bool stopped_by_user = s_stop_req && !s_snooze_until;
    s_ringing = false;
    s_stop_req = false;
    if (stopped_by_user && idx >= 0 && settings_ro()->briefing) audio_briefing();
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
            if (!rings_on(a, i, &tm)) continue;
            last_key[i] = key;
            if ((c->skip_mask >> i) & 1) {   /* skipped once: clear the skip, don't ring */
                EXT_RAM_BSS_ATTR static clock_settings_t tmp2;
                settings_get(&tmp2);
                tmp2.skip_mask &= ~(1 << i);
                if (a->days == 0) tmp2.alarms[i].en = false;
                settings_set(&tmp2);
                ESP_LOGI(TAG, "Alarm %d skipped", i + 1);
                continue;
            }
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
