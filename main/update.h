#pragma once
#include <stdbool.h>

/* Updates from GitHub: the clock checks the "Latest build" release once a day
   (and on request), and can download and install it by itself. */
void update_init(void);
void update_check_now(void);
void update_install(void);              /* download + install + restart */

typedef struct {
    char latest[16];                    /* newest version on GitHub, "" = unknown */
    bool available;                     /* newer than this firmware */
    bool checking, installing;
    int  progress;                      /* 0..100 while installing */
    char err[48];
} update_status_t;
void update_get(update_status_t *out);
