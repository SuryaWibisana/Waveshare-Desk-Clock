#pragma once

/*
 * MINUS (left)  short : previous page
 * PLUS  (right) short : next page            (MINUS/PLUS can be swapped in settings)
 * PLUS  hold 10 s     : factory reset (erase settings + reboot)
 * PWR   (middle) short: screen off / on
 * PWR   hold 2 s      : power off (when running from battery)
 * While an alarm rings: PWR = stop, MINUS/PLUS = snooze
 */
void buttons_init(void);
