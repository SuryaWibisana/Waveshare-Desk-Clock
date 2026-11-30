#pragma once
#include <stdbool.h>

/*
 * Keeps the time across restarts and power-offs (the board has no battery-backed clock).
 *  - Restart / crash / update: the chip's RTC timer keeps running, so the exact
 *    time is restored from RTC memory.
 *  - Power off: the last time saved to flash (every 10 min and at power-off) is
 *    used as an estimate until the internet time arrives.
 */
typedef enum {
    TIME_NONE = 0,      /* nothing known: shows --:-- */
    TIME_ESTIMATE,      /* last saved time after a power-off: may be behind */
    TIME_EXACT,         /* carried across a restart: correct */
    TIME_SYNCED,        /* from the internet this session */
} time_state_t;

/* Call early in app_main (after NVS). Restores the clock if possible. */
time_state_t clocksave_boot(void);

/* Start the periodic saving. */
void clocksave_start(void);

/* NTP delivered the time. */
void clocksave_synced(void);

/* Save right now (power off, factory reset, ...). */
void clocksave_flush(void);

time_state_t clocksave_state(void);

/* Time can be trusted for alarms and announcements. */
static inline bool clocksave_trusted(void)
{
    time_state_t s = clocksave_state();
    return s == TIME_EXACT || s == TIME_SYNCED;
}
