#pragma once
#include <stdbool.h>

typedef struct {
    float voltage;      /* battery volts (filtered) */
    int   percent;      /* 0..100 */
    bool  charging;     /* charger reports charging */
    bool  on_battery;   /* best guess: not on USB power */
    bool  full;         /* charging finished recently while on USB */
    int   eta_min;      /* on battery: minutes left, -1 = not known yet */
    int   full_min;     /* charging: 10 = almost full, -1 = not known (the voltage can't tell more while charging) */
    int   eta_wait;     /* on battery: minutes until the first estimate, -1 = none / ready */
} battery_t;

/* Start battery monitoring (ADC on GPIO1, charge status on GPIO3). */
void power_init(void);

void power_get(battery_t *out);

/* Voltage history (oldest first), one sample every 30 s. Returns count. */
#define BAT_HIST 120
int power_history(float *out, int max);

/* "~7 h left" / "full in ~1 h" / "" (no estimate yet) */
void power_eta_text(const battery_t *b, char *buf, int len);

/* Switch off (battery: real power-off; USB: deep sleep, PWR wakes it). Doesn't return. */
void power_shutdown(void);
/* Call early at boot: releases the pin holds left by a USB power-off. */
void power_release_holds(void);
