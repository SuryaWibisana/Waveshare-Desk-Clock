#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "esp_wifi_types.h"

#define SETUP_AP_PASS "deskclock"   /* WPA2 password of the setup hotspot */

typedef struct {
    bool    sta_connected;
    bool    ap_active;
    bool    time_synced;
    time_t  last_sync;
    int8_t  rssi;
    char    sta_ip[16];
    char    ssid[33];
    char    ap_ssid[33];
    char    hostname[32];
} net_status_t;

/* Start Wi-Fi (STA with stored credentials, fallback AP), SNTP and mDNS. */
void net_init(void);

void net_get_status(net_status_t *out);

/* Apply new NTP server / timezone / hostname at runtime. */
void net_apply_time_settings(void);
void net_apply_hostname(void);

/* Blocking Wi-Fi scan. Returns number of records written. */
int net_scan(wifi_ap_record_t *recs, int max);

/* Open (10 min) / close the setup hotspot from the clock's Wi-Fi setup screen.
   The current Wi-Fi stays connected meanwhile. */
void net_wifi_setup(bool open);
