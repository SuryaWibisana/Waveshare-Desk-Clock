#include "buttons.h"
#include "update.h"
#include "health.h"
#include "board.h"
#include "ui.h"
#include "display.h"
#include "settings.h"
#include "alarm.h"
#include "audio.h"
#include "clocksave.h"
#include "power.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"

static const char *TAG = "buttons";

#define POLL_MS            20
#define DEBOUNCE_MS        40
#define PWR_SHORT_MS       1000     /* released before this: short press */
#define PWR_SCREEN_MS      3000     /* released after this: screen off */
#define PWR_OFF_MS         6000     /* held this long: shut down */
#define RESET_HOLD_MS      10000    /* MINUS + PLUS together */
#define VOL_HOLD_MS        600      /* MINUS/PLUS held this long: volume */
#define VOL_REPEAT_MS      400      /* then one more step every 0.4 s */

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
    int both_ms = 0;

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
        /* installing an update: everything locked except PWR held 6 s (shut down) and a ringing alarm */
        bool locked = !ringing && update_busy();

        /* PWR: short = home page (or stop / silence), hold 3 s = screen off,
           hold 6 s = shut down. A hint on screen tells what releasing will do. */
        {
            static bool was_dark;
            bool down = gpio_get_level(pwr.pin) == 0;
            if (!pwr.armed) {
                if (!down) pwr.armed = true;
            } else if (down) {
                if (pwr.held_ms == 0) was_dark = display_get_brightness() == 0;
                pwr.held_ms += POLL_MS;
                if (pwr.held_ms >= PWR_SHORT_MS) ui_pwr_hold(pwr.held_ms);
                if (pwr.held_ms == PWR_OFF_MS) {
                    ui_pwr_hold(-1);           /* "Switching off" */
                    vTaskDelay(pdMS_TO_TICKS(600));
                    power_shutdown();          /* doesn't return */
                }
            } else if (pwr.held_ms) {
                int held = pwr.held_ms;
                pwr.held_ms = 0;
                ui_pwr_hold(0);
                if (locked) {
                    /* ignored while updating */
                } else if (held >= DEBOUNCE_MS && held < PWR_SHORT_MS) {
                    if (ringing) alarm_stop();              /* PWR stops a ringing alarm */
                    else if (talking) audio_abort();        /* any button silences an announcement */
                    else ui_pwr_short(was_dark);            /* home page, or just wake the screen */
                } else if (held >= PWR_SCREEN_MS && held < PWR_OFF_MS) {
                    ui_screen_off();
                }
            }
        }

        /* MINUS + PLUS held together 10 s: factory reset */
        bool both = gpio_get_level(PIN_BTN_MINUS) == 0 && gpio_get_level(PIN_BTN_PLUS) == 0;
        both_ms = both && !locked ? both_ms + POLL_MS : 0;
        if (both_ms == RESET_HOLD_MS) {
            ESP_LOGW(TAG, "Factory reset");
            health_user_restart("Factory reset (MINUS + PLUS held 10 s)");
            settings_reset();
            esp_restart();
        }

        /* MINUS (left) / PLUS (right): short = page, hold = volume down / up (repeats) */
        btn_t *side[2] = { &minus, &plus };
        for (int k = 0; k < 2; k++) {
            int sgn = k ? 1 : -1;
            int r = poll_btn(side[k], VOL_HOLD_MS);
            if (locked) continue;
            if (both_ms) { side[k]->held_ms = both ? side[k]->held_ms : 0; continue; }
            if (r == 1) {
                if (ringing) alarm_snooze();          /* MINUS/PLUS snooze */
                else if (talking) audio_abort();
                else ui_page_step(sgn * dir);
            } else if (!ringing && side[k]->held_ms >= VOL_HOLD_MS &&
                       (side[k]->held_ms - VOL_HOLD_MS) % VOL_REPEAT_MS == 0) {
                if (talking) audio_abort();
                ui_volume_step(sgn);
            }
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
