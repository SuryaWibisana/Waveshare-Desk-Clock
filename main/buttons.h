#pragma once

/*
 * MINUS (left)  short : previous page
 * PLUS  (right) short : next page            (MINUS/PLUS can be swapped in settings)
 * MINUS / PLUS hold   : volume down / up (radio volume while the radio plays)
 * MINUS + PLUS 10 s   : factory reset (erase settings + reboot)
 * PWR   (middle) short: home page (start page); on a dark screen it only wakes it
 * PWR   hold 3 s      : screen off (released between 3 and 6 s)
 * PWR   hold 6 s      : shut down (battery: power off, USB: deep sleep until PWR)
 * While an alarm rings: PWR = stop, MINUS/PLUS = snooze
 */
void buttons_init(void);
