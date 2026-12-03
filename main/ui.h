#pragma once
#include <stdbool.h>

/* Build all screens. Call once with the LVGL port lock held. */
void ui_init(void);

/* All of these are safe to call from any task. */
void ui_settings_changed(void);   /* reload settings */
void ui_show_info(void);          /* show IP / dashboard address for a few seconds */
void ui_toggle_screen(void);      /* backlight off / on */
void ui_screen_off(void);         /* backlight off until the next press / touch */
void ui_pwr_short(bool was_dark); /* PWR short press: wake, or go to the start page */
void ui_pwr_hold(int held_ms);    /* PWR hold hint: 0 = hide, -1 = "switching off" */
void ui_volume_step(int dir);     /* from the buttons task: -1 quieter, +1 louder */
void ui_page_step(int dir);       /* -1 = previous page, +1 = next page (wraps) */

/* A button or the screen is being used: knocks/taps felt or heard now (and for
   1.5 s after) come from that, not from someone knocking to wake the clock. */
void ui_note_activity(void);

/* kitchen timers (dashboard): seconds left, -1 idle, 0 ready; start / stop */
int  ui_kt_left(int i);
void ui_kt_toggle(int i);
