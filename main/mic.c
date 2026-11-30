#include "mic.h"
#include "audio.h"
#include "settings.h"

#include <math.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"

static const char *TAG = "mic";

#define FRAME        160          /* 10 ms at 16 kHz */
#define MAX_KNOCK_MS 80           /* a knock is short ... */
#define GAP_MIN_MS   100          /* ... and the second one follows */
#define GAP_MAX_MS   700          /*     100..700 ms after the first */

static volatile bool  s_ok;
static volatile float s_db = -90;
static volatile bool  s_double;

bool  mic_ok(void)               { return s_ok; }
float mic_level_dbfs(void)       { return s_db; }
bool  mic_take_double_knock(void){ bool d = s_double; s_double = false; return d; }   /* now: any sudden peak */

/* sensitivity 0 = low, 1 = medium, 2 = high */
static void thresholds(int sens, float *ratio, int *abs_peak)
{
    static const float r[3] = { 14.0f, 8.0f, 5.0f };
    static const int   p[3] = { 6000, 3000, 1500 };
    if (sens < 0 || sens > 2) sens = 1;
    *ratio = r[sens];
    *abs_peak = p[sens];
}

static void mic_task(void *arg)
{
    static int16_t buf[FRAME];
    esp_codec_dev_handle_t dev = audio_mic_dev();
    float floor_rms = 50;            /* background noise estimate */
    float prev_rms = 0;
    int   event_ms = -1;             /* >= 0 while a loud event is running */
    float event_peak_rms = 0;
    int64_t first_knock_us = 0;

    while (1) {
        if (esp_codec_dev_read(dev, buf, sizeof(buf)) != ESP_CODEC_DEV_OK) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        int peak = 0;
        float acc = 0;
        for (int i = 0; i < FRAME; i++) {
            int v = abs(buf[i]);
            if (v > peak) peak = v;
            acc += (float)buf[i] * buf[i];
        }
        float rms = sqrtf(acc / FRAME);
        float db = rms > 1 ? 20.0f * log10f(rms / 32768.0f) : -90;
        s_db = s_db * 0.7f + db * 0.3f;

        if (audio_is_playing()) {        /* don't react to our own speaker */
            event_ms = -1;
            prev_rms = rms;
            continue;
        }

        const clock_settings_t *c = settings_ro();
        float ratio;
        int abs_peak;
        thresholds(c->tap_sens, &ratio, &abs_peak);
        int64_t now = esp_timer_get_time();

        if (event_ms < 0) {
            /* sharp onset well above the background */
            if (peak > abs_peak && rms > floor_rms * ratio && rms > prev_rms * 2.5f) {
                event_ms = 0;
                event_peak_rms = rms;
                s_double = true;                 /* a sudden loud sound (clap, voice, knock) wakes the screen */
            } else {
                floor_rms = floor_rms * 0.995f + rms * 0.005f;   /* adapt slowly */
                if (floor_rms < 20) floor_rms = 20;
            }
        } else {
            event_ms += 10;
            if (rms > event_peak_rms) event_peak_rms = rms;
            if (rms < event_peak_rms * 0.3f) {                    /* decayed: event over */
                if (event_ms <= MAX_KNOCK_MS) {
                    int gap = (int)((now - first_knock_us) / 1000);
                    if (first_knock_us && gap >= GAP_MIN_MS && gap <= GAP_MAX_MS) {
                        s_double = true;
                        first_knock_us = 0;
                        ESP_LOGI(TAG, "Double knock");
                    } else {
                        first_knock_us = now - event_ms * 1000;
                    }
                }
                event_ms = -1;
            } else if (event_ms > 400) {                          /* long sound: speech/music */
                event_ms = -1;
                first_knock_us = 0;
            }
        }
        if (first_knock_us && now - first_knock_us > GAP_MAX_MS * 1000) first_knock_us = 0;
        prev_rms = rms;
    }
}

void mic_init(void)
{
    if (!audio_mic_dev()) return;
    /* PSRAM stack: this task never writes flash */
    if (xTaskCreateWithCaps(mic_task, "mic", 4096, NULL, 4, NULL, MALLOC_CAP_SPIRAM) == pdPASS) s_ok = true;
    else ESP_LOGE(TAG, "mic task: out of memory");
}
