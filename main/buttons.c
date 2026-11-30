#include "buttons.h"
#include "board.h"
#include "ui.h"
#include "display.h"
#include "settings.h"
#include "alarm.h"
#include "audio.h"
#include "clocksave.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"

static const char *TAG = "buttons";

#define POLL_MS            20
#define DEBOUNCE_MS        40
#define PWR_OFF_HOLD_MS    2000
#define RESET_HOLD_MS      10000

typedef struct {
    gpio_num_t pin;
    int  held_ms;
    bool armed;      /* must be seen released once before it counts */
} btn_t;

/* returns: 0 = nothing, 1 = short press released, 2 = long-hold threshold reached */
static int poll_btn(btn_t *b, int long_ms)
{
    bool down = gpio_get_level(b->pin) == 0;
    if (!b->armed) {
        if (!down) b->armed = true;
        return 0;
    }
    if (down) {
        b->held_ms += POLL_MS;
        return b->held_ms == long_ms ? 2 : 0;
    }
    int r = (b->held_ms >= DEBOUNCE_MS && b->held_ms < long_ms) ? 1 : 0;
    b->held_ms = 0;
    return r;
}

static void btn_task(void *arg)
{
    /* PWR is still held when the board powers up from battery, MINUS (BOOT)
       may be held while flashing: ignore each until released once. */
    btn_t pwr   = { .pin = PIN_BTN_PWR };
    btn_t minus = { .pin = PIN_BTN_MINUS };
    btn_t plus  = { .pin = PIN_BTN_PLUS };

    while (1) {
        const clock_settings_t *cfg = settings_ro();
        int dir = cfg->swap_btns ? -1 : 1;

        /* a pressed button clicks and jolts the board: not a "knock to wake" */
        if (gpio_get_level(PIN_BTN_PWR) == 0 || gpio_get_level(PIN_BTN_MINUS) == 0 ||
            gpio_get_level(PIN_BTN_PLUS) == 0) ui_note_activity();

        bool ringing = alarm_is_ringing();
        /* announcement / test sound: a button only silences it. Not the radio:
           there the buttons keep working (page change, screen off). */
        bool talking = !ringing && audio_is_announcing();

        switch (poll_btn(&pwr, PWR_OFF_HOLD_MS)) {
        case 1:
            if (ringing) alarm_stop();         /* PWR stops a ringing alarm */
            else if (talking) audio_abort();   /* any button silences an announcement */
            else ui_toggle_screen();
            break;
        case 2:
            ESP_LOGI(TAG, "Power off");
            clocksave_flush();                 /* remember the time for next power-on */
            display_set_brightness(0);
            gpio_set_level(PIN_BAT_HOLD, 0);   /* cuts power when on battery */
            break;
        }

        if (poll_btn(&minus, 100000) == 1) {
            if (ringing) alarm_snooze();
            else if (talking) audio_abort();
            else ui_page_step(-dir);
        }

        switch (poll_btn(&plus, RESET_HOLD_MS)) {
        case 1:
            if (ringing) alarm_snooze();       /* MINUS/PLUS snooze */
            else if (talking) audio_abort();
            else ui_page_step(dir);
            break;
        case 2:
            ESP_LOGW(TAG, "Factory reset");
            settings_reset();
            esp_restart();
            break;
        }

        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
}

void buttons_init(void)
{
    const gpio_config_t io = {
        .pin_bit_mask = (1ULL << PIN_BTN_PWR) | (1ULL << PIN_BTN_PLUS) | (1ULL << PIN_BTN_MINUS),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&io);
    xTaskCreate(btn_task, "buttons", 3072, NULL, 3, NULL);
}
