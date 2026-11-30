#include "net.h"
#include "eventlog.h"
#include "settings.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "mdns.h"
#include "clocksave.h"
#include "freertos/idf_additions.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"

static const char *TAG = "net";

#define STA_FAILS_BEFORE_AP   4          /* failed attempts before opening setup AP */
#define STA_RETRY_MS          15000      /* retry period while AP is up */
#define AP_OFF_DELAY_US       (60LL * 1000 * 1000)  /* close AP 60 s after STA connects */

static esp_netif_t *s_sta_netif;
static esp_netif_t *s_ap_netif;
static SemaphoreHandle_t s_lock;
static net_status_t s_st;
static int s_fail_count;
static bool s_have_creds;
static bool s_scanning;
static esp_timer_handle_t s_retry_timer;
static esp_timer_handle_t s_ap_off_timer;
static bool s_sntp_running;
static volatile bool s_setup_open;       /* opened from the clock's Wi-Fi setup screen */

#define SETUP_OPEN_US   (10LL * 60 * 1000 * 1000)   /* manual setup hotspot: 10 min */

/* ---------------- time ---------------- */

static void apply_tz(void)
{
    const clock_settings_t *cfg = settings_ro();
    setenv("TZ", cfg->tz, 1);
    tzset();
}

static void sntp_synced_cb(struct timeval *tv)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool first = !s_st.time_synced;
    s_st.time_synced = true;
    s_st.last_sync = tv->tv_sec;
    xSemaphoreGive(s_lock);
    if (first) elog("Time synced (NTP)");
    clocksave_synced();
    ESP_LOGI(TAG, "Time synchronised");
}

static void sntp_start(void)
{
    const clock_settings_t *cfg = settings_ro();

    /* ESP_NETIF_SNTP_DEFAULT_CONFIG keeps a pointer to the server string,
       so use a static buffer that outlives this function. */
    static char server[64];
    strlcpy(server, cfg->ntp[0] ? cfg->ntp : "pool.ntp.org", sizeof(server));

    esp_sntp_config_t sc = ESP_NETIF_SNTP_DEFAULT_CONFIG(server);
    sc.sync_cb = sntp_synced_cb;
    esp_netif_sntp_init(&sc);
    s_sntp_running = true;
    ESP_LOGI(TAG, "SNTP started (%s)", server);
}

void net_apply_time_settings(void)
{
    apply_tz();
    if (s_sntp_running) {
        esp_netif_sntp_deinit();
        s_sntp_running = false;
    }
    sntp_start();
}

/* ---------------- mDNS ---------------- */

static void mdns_start(void)
{
    const clock_settings_t *cfg = settings_ro();
    if (mdns_init() != ESP_OK) {
        ESP_LOGW(TAG, "mDNS init failed");
        return;
    }
    mdns_hostname_set(cfg->hostname);
    mdns_instance_name_set("ESP32 Desk Clock");
    mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(s_st.hostname, cfg->hostname, sizeof(s_st.hostname));
    xSemaphoreGive(s_lock);
}

void net_apply_hostname(void)
{
    const clock_settings_t *cfg = settings_ro();
    mdns_hostname_set(cfg->hostname);
    esp_netif_set_hostname(s_sta_netif, cfg->hostname);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(s_st.hostname, cfg->hostname, sizeof(s_st.hostname));
    xSemaphoreGive(s_lock);
}

/* ---------------- Wi-Fi ---------------- */

static void ap_enable(bool on)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool was = s_st.ap_active;
    s_st.ap_active = on;
    xSemaphoreGive(s_lock);
    if (was == on) return;

    ESP_LOGI(TAG, "Setup AP %s", on ? "ON" : "OFF");
    esp_wifi_set_mode(on ? WIFI_MODE_APSTA : WIFI_MODE_STA);
    if (on) esp_timer_start_periodic(s_retry_timer, STA_RETRY_MS * 1000LL);
    else    esp_timer_stop(s_retry_timer);
}

static void retry_timer_cb(void *arg)
{
    if (s_have_creds && !s_st.sta_connected && !s_scanning) {
        esp_wifi_connect();
    }
}

static void ap_off_timer_cb(void *arg)
{
    s_setup_open = false;
    if (s_st.sta_connected) ap_enable(false);
}

/* ---------------- captive portal DNS ----------------
   While the setup hotspot is on, every name resolves to 192.168.4.1, so a
   phone that joins shows its "sign in to network" page = the setup page. */

static void dns_task(void *arg)
{
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (sock < 0 || bind(sock, (struct sockaddr *)&a, sizeof(a)) < 0) {
        ESP_LOGE(TAG, "DNS: no socket");
        if (sock >= 0) close(sock);
        vTaskDelete(NULL);
        return;
    }
    struct timeval tv = { .tv_sec = 1 };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    uint8_t buf[512];
    while (1) {
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        int n = recvfrom(sock, buf, sizeof(buf) - 16, 0, (struct sockaddr *)&from, &fl);
        if (n < 12 || !s_st.ap_active) continue;
        if (buf[2] & 0x80) continue;                        /* not a query */
        /* find the end of the first question */
        int p = 12;
        while (p < n && buf[p]) p += buf[p] + 1;
        p += 5;                                             /* zero byte + type + class */
        if (p > n || ((buf[4] << 8) | buf[5]) < 1) continue;
        uint16_t qtype = (buf[p - 4] << 8) | buf[p - 3];
        buf[2] = 0x84 | (buf[2] & 0x01);                    /* response, authoritative, keep RD */
        buf[3] = 0x80;                                      /* RA, no error */
        buf[4] = 0; buf[5] = 1;                             /* one question */
        buf[8] = buf[9] = buf[10] = buf[11] = 0;
        int len = p;
        if (qtype == 1) {                                   /* A record -> 192.168.4.1 */
            buf[6] = 0; buf[7] = 1;
            const uint8_t ans[16] = { 0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 192, 168, 4, 1 };
            memcpy(buf + len, ans, sizeof(ans));
            len += sizeof(ans);
        } else {
            buf[6] = buf[7] = 0;                            /* no answer (e.g. AAAA) */
        }
        sendto(sock, buf, len, 0, (struct sockaddr *)&from, fl);
    }
}

void net_wifi_setup(bool open)
{
    if (open) {
        s_setup_open = true;
        ap_enable(true);
        esp_timer_stop(s_ap_off_timer);
        esp_timer_start_once(s_ap_off_timer, SETUP_OPEN_US);
    } else {
        s_setup_open = false;
        esp_timer_stop(s_ap_off_timer);
        if (s_st.sta_connected) ap_enable(false);
    }
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (s_have_creds) esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_st.sta_connected = false;
        s_st.sta_ip[0] = 0;
        xSemaphoreGive(s_lock);
        if (s_scanning) return;          /* we disconnected on purpose to scan */

        s_fail_count++;
        ESP_LOGW(TAG, "STA disconnected (attempt %d)", s_fail_count);
        if (s_fail_count >= STA_FAILS_BEFORE_AP) {
            ap_enable(true);            /* retry timer keeps trying in the background */
        } else {
            esp_wifi_connect();
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_st.sta_connected = true;
        snprintf(s_st.sta_ip, sizeof(s_st.sta_ip), IPSTR, IP2STR(&e->ip_info.ip));
        xSemaphoreGive(s_lock);
        s_fail_count = 0;
        ESP_LOGI(TAG, "Connected, IP %s", s_st.sta_ip);
        elog("Wi-Fi connected to %s, IP %s", s_st.ssid, s_st.sta_ip);

        /* force an immediate time re-sync now that we're online */
        if (s_sntp_running) esp_netif_sntp_start();

        if (s_st.ap_active && !s_setup_open) {     /* the setup screen keeps it open */
            esp_timer_stop(s_ap_off_timer);
            esp_timer_start_once(s_ap_off_timer, AP_OFF_DELAY_US);
        }
    }
}

void net_get_status(net_status_t *out)
{
    if (!s_lock) {                 /* called before net_init() */
        memset(out, 0, sizeof(*out));
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_st;
    xSemaphoreGive(s_lock);

    if (out->sta_connected) {
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) out->rssi = ap.rssi;
    }
}

int net_scan(wifi_ap_record_t *recs, int max)
{
    s_scanning = true;
    /* a pending connect attempt blocks scanning; abort it if not connected */
    if (!s_st.sta_connected) esp_wifi_disconnect();

    wifi_scan_config_t sc = { .show_hidden = false };
    esp_err_t err = esp_wifi_scan_start(&sc, true);
    uint16_t n = 0;
    if (err == ESP_OK) {
        n = (uint16_t)max;
        esp_wifi_scan_get_ap_records(&n, recs);
    } else {
        ESP_LOGW(TAG, "Scan failed: %s", esp_err_to_name(err));
    }
    s_scanning = false;
    if (s_have_creds && !s_st.sta_connected && !s_st.ap_active) esp_wifi_connect();
    return n;
}

void net_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    apply_tz();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_sta_netif = esp_netif_create_default_wifi_sta();
    s_ap_netif  = esp_netif_create_default_wifi_ap();

    wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wcfg));
    esp_wifi_set_storage(WIFI_STORAGE_RAM);   /* we keep credentials in our own NVS blob */

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL));

    const esp_timer_create_args_t rt = { .callback = retry_timer_cb, .name = "sta_retry" };
    esp_timer_create(&rt, &s_retry_timer);
    const esp_timer_create_args_t at = { .callback = ap_off_timer_cb, .name = "ap_off" };
    esp_timer_create(&at, &s_ap_off_timer);

    const clock_settings_t *cfg = settings_ro();
    esp_netif_set_hostname(s_sta_netif, cfg->hostname);

    /* Setup AP: "DeskClock-XXXX" */
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    wifi_config_t ap = { 0 };
    snprintf((char *)ap.ap.ssid, sizeof(ap.ap.ssid), "DeskClock-%02X%02X", mac[4], mac[5]);
    ap.ap.ssid_len = strlen((char *)ap.ap.ssid);
    strlcpy((char *)ap.ap.password, SETUP_AP_PASS, sizeof(ap.ap.password));
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap.ap.max_connection = 4;
    ap.ap.channel = 1;
    strlcpy(s_st.ap_ssid, (char *)ap.ap.ssid, sizeof(s_st.ap_ssid));

    wifi_config_t sta = { 0 };
    strlcpy((char *)sta.sta.ssid, cfg->ssid, sizeof(sta.sta.ssid));
    strlcpy((char *)sta.sta.password, cfg->pass, sizeof(sta.sta.password));
    sta.sta.threshold.authmode = cfg->pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    sta.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    sta.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    strlcpy(s_st.ssid, cfg->ssid, sizeof(s_st.ssid));

    s_have_creds = cfg->ssid[0] != 0;

    /* Configure both interfaces in APSTA mode, then drop to STA if we have
       credentials. Without credentials go straight to setup mode. */
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    if (s_have_creds) {
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    }
    s_st.ap_active = !s_have_creds;
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);

    ESP_LOGI(TAG, "Wi-Fi started (%s)", s_have_creds ? "station" : "setup AP only");

    /* hotspot clients get the clock as their DNS server (captive portal) */
    esp_netif_dns_info_t dns = { .ip.type = ESP_IPADDR_TYPE_V4 };
    dns.ip.u_addr.ip4.addr = ESP_IP4TOADDR(192, 168, 4, 1);
    uint8_t offer = 0x02;                             /* OFFER_DNS */
    esp_netif_dhcps_stop(s_ap_netif);
    esp_netif_set_dns_info(s_ap_netif, ESP_NETIF_DNS_MAIN, &dns);
    esp_netif_dhcps_option(s_ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &offer, sizeof(offer));
    esp_netif_dhcps_start(s_ap_netif);
    if (xTaskCreateWithCaps(dns_task, "dns", 3072, NULL, 2, NULL, MALLOC_CAP_SPIRAM) != pdPASS)
        ESP_LOGW(TAG, "DNS task: out of memory");

    sntp_start();
    mdns_start();
}
