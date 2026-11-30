#pragma once
#include <stdbool.h>
#include <time.h>

#define SNOOZE_MIN      9
#define ALARM_MAX_RING  (10 * 60)   /* stop by itself after 10 minutes */

void alarm_init(void);

bool alarm_is_ringing(void);
int  alarm_ringing_index(void);       /* which alarm, -1 = test */
void alarm_stop(void);               /* with "shake to stop" on, this only shows the hint */
void alarm_stop_force(void);         /* dashboard: stops even with shake to stop */
void alarm_shaken(void);             /* IMU: the clock was shaken */
bool alarm_shake_hint(void);         /* show "Shake to stop" now */
bool alarm_is_holiday(const struct tm *tm);   /* Hungarian public holiday */
int  alarm_next_index(time_t now, time_t *when);   /* next alarm (skips counted), -1 none */
void alarm_skip_toggle(void);        /* skip the next alarm once / undo all skips */
void alarm_snooze(void);
time_t alarm_snooze_until(void);      /* 0 if not snoozed */
void alarm_test(void);                /* ring now (dashboard test button) */

/* Any alarm enabled? */
bool alarm_any_enabled(void);

/* Epoch of the next enabled alarm (within 8 days), 0 if none. */
time_t alarm_next(time_t now);
