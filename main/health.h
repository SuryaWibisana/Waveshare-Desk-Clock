#pragma once
#include <stdbool.h>
#include <stdint.h>

/*
 * Crash protection
 *  - Safe mode: after 3 crashes in a row (each within 2 min of boot) only the
 *    essentials start (display, Wi-Fi, web dashboard) so a fixed firmware can
 *    always be uploaded.
 *  - OTA rollback: a newly installed firmware is only confirmed after it ran
 *    90 s with the web dashboard up. If it crashes or the dashboard doesn't
 *    come up, the bootloader returns to the previous version.
 *  - RAM watch: the lowest free internal RAM is tracked and reported.
 */

/* Call first in app_main. Returns true if this boot runs in safe mode. */
bool health_boot(void);

/* Start the background checks (after the web server was started). */
void health_start(void);

bool health_safe_mode(void);
bool health_low_mem(void);          /* internal RAM dropped below the warning level */
uint32_t health_int_free(void);     /* current free internal RAM, bytes */
uint32_t health_int_min(void);      /* lowest free internal RAM since boot, bytes */
const char *health_ota_state(void); /* "confirmed", "testing", "-" */

/* Before a restart / shut-down the user asked for: logs it and confirms new
   firmware that is running fine, so it isn't rolled back. */
void health_user_restart(const char *why);
