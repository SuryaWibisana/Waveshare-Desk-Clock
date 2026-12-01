#include "update.h"
#include "eventlog.h"
#include "health.h"
#include "net.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_app_desc.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_crt_bundle.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* the GitHub repository whose "latest" release holds the newest build */
#ifndef UPDATE_REPO
#define UPDATE_REPO "SuryaWibisana/Waveshare-Desk-Clock"
#endif
#define BASE "https://github.com/" UPDATE_REPO "/releases/download/latest/"

static const char *TAG = "update";
static update_status_t s_st;
static volatile int s_req;               /* 1 = check, 2 = install */

/* "1.10.2" > "1.9.7" */
static int vcmp(const char *a, const char *b)
{
    for (int i = 0; i < 3; i++) {
        long x = strtol(a, (char **)&a, 10), y = strtol(b, (char **)&b, 10);
        if (x != y) return x < y ? -1 : 1;
        if (*a == '.') a++;
        if (*b == '.') b++;
    }
    return 0;
}

static void check(void)
{
    s_st.checking = true;
    char buf[24] = "";
    esp_http_client_config_t hc = { .url = BASE "version.txt", .crt_bundle_attach = esp_crt_bundle_attach,
                                    .timeout_ms = 10000, .max_redirection_count = 5, .buffer_size = 2048 };
    esp_http_client_handle_t cl = esp_http_client_init(&hc);
    int n = 0;
    if (cl && esp_http_client_open(cl, 0) == ESP_OK) {
        esp_http_client_fetch_headers(cl);
        int st = esp_http_client_get_status_code(cl);
        for (int hop = 0; hop < 5 && st >= 300 && st < 400; hop++) {      /* GitHub sends a redirect */
            esp_http_client_set_redirection(cl);
            esp_http_client_close(cl);
            if (esp_http_client_open(cl, 0) != ESP_OK) break;
            esp_http_client_fetch_headers(cl);
            st = esp_http_client_get_status_code(cl);
        }
        if (st == 200) n = esp_http_client_read(cl, buf, sizeof(buf) - 1);
        else snprintf(s_st.err, sizeof(s_st.err), "GitHub answered %d", st);
    } else {
        snprintf(s_st.err, sizeof(s_st.err), "Can't reach GitHub");
    }
    if (cl) { esp_http_client_close(cl); esp_http_client_cleanup(cl); }
    if (n > 0) {
        buf[n] = 0;
        buf[strcspn(buf, "\r\n ")] = 0;
        strlcpy(s_st.latest, buf, sizeof(s_st.latest));
        s_st.available = vcmp(buf, esp_app_get_description()->version) > 0;
        s_st.err[0] = 0;
        ESP_LOGI(TAG, "Latest on GitHub: %s (%s)", buf, s_st.available ? "update available" : "up to date");
    }
    s_st.checking = false;
}

static void install(void)
{
    if (!s_st.available) return;
    s_st.installing = true;
    s_st.progress = 0;
    elog("Update from GitHub: installing v%s", s_st.latest);
    esp_http_client_config_t hc = { .url = BASE "desk_clock_ota.bin", .crt_bundle_attach = esp_crt_bundle_attach,
                                    .timeout_ms = 20000, .max_redirection_count = 5, .buffer_size = 4096,
                                    .buffer_size_tx = 2048, .keep_alive_enable = true };
    esp_https_ota_config_t oc = { .http_config = &hc };
    esp_https_ota_handle_t h = NULL;
    esp_err_t err = esp_https_ota_begin(&oc, &h);
    if (err == ESP_OK) {
        int total = esp_https_ota_get_image_size(h);
        while ((err = esp_https_ota_perform(h)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
            int got = esp_https_ota_get_image_len_read(h);
            if (total > 0) s_st.progress = (int)((int64_t)got * 100 / total);
        }
        if (err == ESP_OK && esp_https_ota_is_complete_data_received(h)) err = esp_https_ota_finish(h);
        else { esp_https_ota_abort(h); if (err == ESP_OK) err = ESP_FAIL; }
    }
    if (err == ESP_OK) {
        s_st.progress = 100;
        elog("Update installed - restarting into v%s", s_st.latest);
        vTaskDelay(pdMS_TO_TICKS(1500));
        esp_restart();
    }
    snprintf(s_st.err, sizeof(s_st.err), "Update failed (%s)", esp_err_to_name(err));
    elog("%s", s_st.err);
    s_st.installing = false;
}

static void update_task(void *arg)
{
    int64_t next_check = esp_timer_get_time() + 2LL * 60 * 1000000;      /* 2 min after start */
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(500));
        net_status_t ns;
        net_get_status(&ns);
        int r = s_req;
        s_req = 0;
        if (!ns.sta_connected || !ns.time_synced) {
            if (r) snprintf(s_st.err, sizeof(s_st.err), "No internet yet");
            continue;
        }
        if (r == 2) { if (!s_st.available) check(); install(); continue; }
        if (r == 1 || esp_timer_get_time() > next_check) {
            check();
            next_check = esp_timer_get_time() + 24LL * 3600 * 1000000;   /* daily */
        }
    }
}

void update_check_now(void) { s_req = 1; }
void update_install(void)   { s_req = 2; }
void update_get(update_status_t *out) { *out = s_st; }

void update_init(void)
{
    /* internal-RAM stack: this task writes to flash */
    if (xTaskCreate(update_task, "update", 8192, NULL, 3, NULL) != pdPASS) ESP_LOGE(TAG, "no task");
}
