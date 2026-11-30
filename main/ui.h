#pragma once
#include <stdbool.h>

/* Build all screens. Call once with the LVGL port lock held. */
void ui_init(void);

/* All of these are safe to call from any task. */
void ui_settings_changed(void);   /* reload settings */
void ui_show_info(void);          /* show IP / dashboard address for a few seconds */
void ui_toggle_screen(void);      /* backlight off / on */
void ui_page_step(int dir);       /* -1 = previous page, +1 = next page (wraps) */

/* A button or the screen is being used: knocks/taps felt or heard now (and for
   1.5 s after) come from that, not from someone knocking to wake the clock. */
void ui_note_activity(void);
