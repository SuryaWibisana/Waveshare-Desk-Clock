#include "update.h"
#include "eventlog.h"
#include "health.h"
#include "net.h"
#include "storage.h"
#include "audio.h"
#include <sys/stat.h>
#include "esp_heap_caps.h"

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
#define VOICES "https://github.com/" UPDATE_REPO "/releases/download/voices/"

static const char *TAG = "update";
static update_status_t s_st;
static volatile int s_req;               /* 1 = check, 2 = install, 3 = voice list, 4 = voice download */

/* ---- voice packs from GitHub -> microSD card ---- */
static voice_dl_t s_vd;
static char s_vd_want[VOICE_NAME_LEN + 1];   /* name, or "*" = all */

/* opens url following GitHub's redirects; returns the client (status 200) or NULL */
static esp_http_client_handle_t open_url(const char *url, int *len)
{
    esp_http_client_config_t hc = { .url = url, .crt_bundle_attach = esp_crt_bundle_attach,
                                    .timeout_ms = 15000, .buffer_size = 4096, .buffer_size_tx = 2048,
                                    .max_redirection_count = 5 };
    esp_http_client_handle_t cl = esp_http_client_init(&hc);
    if (!cl) return NULL;
    if (esp_http_client_open(cl, 0) == ESP_OK) {
        *len = (int)esp_http_client_fetch_headers(cl);
        int st = esp_http_client_get_status_code(cl);
        for (int hop = 0; hop < 5 && st >= 300 && st < 400; hop++) {
            esp_http_client_set_redirection(cl);
            esp_http_client_close(cl);
            if (esp_http_client_open(cl, 0) != ESP_OK) break;
            *len = (int)esp_http_client_fetch_headers(cl);
            st = esp_http_client_get_status_code(cl);
        }
        if (st == 200) return cl;
        snprintf(s_vd.err, sizeof(s_vd.err), "GitHub answered %d", st);
    } else {
        snprintf(s_vd.err, sizeof(s_vd.err), "Can't reach GitHub");
    }
    esp_http_client_close(cl);
    esp_http_client_cleanup(cl);
    return NULL;
}

static void voice_list(void)
{
    s_vd.busy = true;
    int len = 0;
    esp_http_client_handle_t cl = open_url(VOICES "voices.txt", &len);
    if (cl) {
        char buf[1024];
        int n = 0, r;
        while (n < (int)sizeof(buf) - 1 && (r = esp_http_client_read(cl, buf + n, sizeof(buf) - 1 - n)) > 0) n += r;
        buf[n] = 0;
        esp_http_client_close(cl);
        esp_http_client_cleanup(cl);
        s_vd.count = 0;
        for (char *tok = strtok(buf, "\r\n "); tok && s_vd.count < VOICE_MAX; tok = strtok(NULL, "\r\n "))
            if (strlen(tok) <= VOICE_NAME_LEN) strlcpy(s_vd.names[s_vd.count++], tok, VOICE_NAME_LEN + 1);
        s_vd.listed = true;
        s_vd.err[0] = 0;
    }
    s_vd.busy = false;
}

static bool voice_get(const char *name)
{
    if (!storage_mounted()) { snprintf(s_vd.err, sizeof(s_vd.err), "No microSD card"); return false; }
    strlcpy(s_vd.current, name, sizeof(s_vd.current));
    s_vd.progress = 0;
    char url[160], tmp[80], dst[80];
    snprintf(url, sizeof(url), VOICES "%s.pcm", name);
    snprintf(tmp, sizeof(tmp), SD_MOUNT "/voices/%s.tmp", name);
    snprintf(dst, sizeof(dst), SD_MOUNT "/voices/%s.pcm", name);
    mkdir(SD_MOUNT "/voices", 0775);
    int len = 0;
    esp_http_client_handle_t cl = open_url(url, &len);
    if (!cl) return false;
    FILE *f = fopen(tmp, "wb");
    bool ok = f != NULL;
    if (!ok) snprintf(s_vd.err, sizeof(s_vd.err), "Can't write to the card");
    char *buf = heap_caps_malloc(8192, MALLOC_CAP_SPIRAM);
    int got = 0, r;
    while (ok && buf && (r = esp_http_client_read(cl, buf, 8192)) > 0) {
        if (fwrite(buf, 1, r, f) != (size_t)r) { ok = false; snprintf(s_vd.err, sizeof(s_vd.err), "Card full?"); }
        got += r;
        if (len > 0) s_vd.progress = (int)((int64_t)got * 100 / len);
    }
    free(buf);
    if (f) fclose(f);
    esp_http_client_close(cl);
    esp_http_client_cleanup(cl);
    if (ok && (got < 1024 || (len > 0 && got != len))) { ok = false; snprintf(s_vd.err, sizeof(s_vd.err), "Download cut off"); }
    if (ok) { remove(dst); ok = rename(tmp, dst) == 0; }
    if (!ok) remove(tmp);
    else { s_vd.progress = 100; elog("Voice pack downloaded: %s (%d KB)", name, got / 1024); }
    return ok;
}

static void voice_download(void)
{
    s_vd.busy = true;
    s_vd.err[0] = 0;
    if (!s_vd.listed) voice_list();
    s_vd.busy = true;
    if (!strcmp(s_vd_want, "*")) {
        for (int i = 0; i < s_vd.count && !s_vd.err[0]; i++) voice_get(s_vd.names[i]);
    } else {
        voice_get(s_vd_want);
    }
    s_vd.current[0] = 0;
    s_vd.busy = false;
    audio_voice_reload();                    /* the chosen voice may have just arrived */
}

void voice_dl_list(void) { s_req = 3; }
void voice_dl_get(const char *name) { strlcpy(s_vd_want, name, sizeof(s_vd_want)); s_req = 4; }
void voice_dl_status(voice_dl_t *out) { *out = s_vd; }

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
                                    .timeout_ms = 10000, .max_redirection_count = 5,
                                    .buffer_size = 4096, .buffer_size_tx = 2048 };   /* GitHub's redirect URLs are ~1 KB */
    esp_http_client_handle_t cl = esp_http_client_init(&hc);
    int n = 0;
    if (cl && esp_http_client_open(cl, 0) == ESP_OK) {
        esp_http_client_fetch_headers(cl);
        int st = esp_http_client_get_status_code(cl);
        for (int hop = 0; hop < 5 && st >= 300 && st < 400; hop++) {      /* GitHub sends a redirect */
            esp_http_client_set_redirection(cl);
            esp_http_client_close(cl);
            if (esp_http_client_open(cl, 0) != ESP_OK) { st = -1; break; }
            esp_http_client_fetch_headers(cl);
            st = esp_http_client_get_status_code(cl);
        }
        if (st == 200) n = esp_http_client_read(cl, buf, sizeof(buf) - 1);
        else if (st < 0) snprintf(s_st.err, sizeof(s_st.err), "Download server not reachable");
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
    s_st.err[0] = 0;
    s_st.progress = 0;
    s_st.installing = true;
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
            if (r) snprintf(r >= 3 ? s_vd.err : s_st.err, sizeof(s_st.err), "No internet yet");
            continue;
        }
        if (r == 2) { if (!s_st.available) check(); install(); continue; }
        if (r == 3) { voice_list(); continue; }
        if (r == 4) { voice_download(); continue; }
        if (r == 1 || esp_timer_get_time() > next_check) {
            check();
            next_check = esp_timer_get_time() + 24LL * 3600 * 1000000;   /* daily */
        }
    }
}

void update_check_now(void) { s_req = 1; }
void update_install(void)   { s_req = 2; }
void update_get(update_status_t *out) { *out = s_st; }
bool update_busy(void) { return s_st.installing; }
void update_upload_begin(const char *ver)
{
    snprintf(s_st.latest, sizeof(s_st.latest), "%s", ver);
    s_st.err[0] = 0;
    s_st.progress = 0;
    s_st.installing = true;
}
void update_upload_progress(int pct) { s_st.progress = pct; }
void update_upload_end(const char *err)
{
    if (!err) { s_st.progress = 100; return; }       /* stays "installing" until the restart */
    snprintf(s_st.err, sizeof(s_st.err), "%s", err);
    s_st.installing = false;
}

void update_init(void)
{
    /* internal-RAM stack: this task writes to flash */
    if (xTaskCreate(update_task, "update", 8192, NULL, 3, NULL) != pdPASS) ESP_LOGE(TAG, "no task");
}
