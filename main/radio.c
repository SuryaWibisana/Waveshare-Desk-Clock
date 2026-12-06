/* Internet radio: a network task pulls the MP3 stream into a PSRAM buffer,
   the audio task decodes it (audio.c, play_radio / alarm cycle). */
#include "radio.h"
#include "esp_attr.h"
#include "audio.h"
#include "settings.h"
#include "net.h"
#include <string.h>
#include <stdlib.h>
#include <strings.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/stream_buffer.h"
#include "freertos/idf_additions.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_transport.h"
#include "esp_transport_ssl.h"
#include "esp_transport_tcp.h"
#include "esp_crt_bundle.h"

static const char *TAG = "radio";

#define SB_SIZE      (96 * 1024)        /* ~6 s at 128 kbit/s */
#define PREBUFFER    (24 * 1024)
#define CHUNK        2048

enum { RM_OFF, RM_RADIO, RM_ALARM };

static StreamBufferHandle_t s_sb;
static volatile int  s_mode = RM_OFF;
static volatile int  s_want = -1;       /* station the network task should stream */
static volatile uint32_t s_gen;         /* changes on every open / close */
static volatile bool s_connected, s_playing, s_audio_active;
static volatile int64_t s_sleep_until;
static int  s_station;
static int  s_vol = 40;
static char s_err[48];
static char s_title[64];                /* ICY StreamTitle, ASCII only (the font has no accents) */

static const char *const NOISE_NAMES[RADIO_NOISE] = { "Rain", "Sea", "White noise" };

/* UTF-8 -> ASCII for the screen font: accented Latin letters lose the accent */
static void to_ascii(const char *in, char *out, size_t max)
{
    static const char T[] = "AAAAAA?CEEEEIIII?NOOOOO??UUUUY??aaaaaa?ceeeeiiii?nooooo??uuuuy?yAaAaAaCcCcCcCcDd??EeEeEeEeEeGgGgGgGgHh??IiIiIiIiI?IiJjKk?LlLlLlLl??NnNnNnn??OoOoOo??RrRrRrSsSsSsSsTtTt??UuUuUuUuUuUuWwYyYZzZzZzs";   /* U+00C0..U+017F */
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && o + 1 < max; ) {
        unsigned cp = *p;
        int len = 1;
        if (cp >= 0xC0 && cp < 0xE0 && (p[1] & 0xC0) == 0x80) { cp = (cp & 0x1F) << 6 | (p[1] & 0x3F); len = 2; }
        else if (cp >= 0xE0 && cp < 0xF0 && p[1] && p[2]) { cp = '?'; len = 3; }
        else if (cp >= 0xF0 && p[1] && p[2] && p[3]) { cp = '?'; len = 4; }
        if (cp >= 0xC0 && cp < 0x180) cp = (unsigned char)T[cp - 0xC0];
        else if (cp >= 0x80) cp = cp == 0xA0 ? ' ' : '?';
        out[o++] = (char)cp;
        p += len;
    }
    out[o] = 0;
}

/* "StreamTitle='Artist - Song';StreamUrl='';" */
static void parse_meta(const char *m)
{
    const char *p = strstr(m, "StreamTitle='");
    if (!p) return;
    p += 13;
    const char *e = strstr(p, "';");
    if (!e) e = p + strlen(p);
    char raw[96];
    size_t n = (size_t)(e - p) < sizeof(raw) - 1 ? (size_t)(e - p) : sizeof(raw) - 1;
    memcpy(raw, p, n);
    raw[n] = 0;
    to_ascii(raw, s_title, sizeof(s_title));
}

/* ---------------- network side ---------------- */

static bool strcasestr_n(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    for (; *hay && *hay != '\r' && *hay != '\n'; hay++)
        if (!strncasecmp(hay, needle, n)) return true;
    return false;
}

static void set_err(const char *m)
{
    snprintf(s_err, sizeof(s_err), "%s", m);
    ESP_LOGW(TAG, "%s", m);
}

/* Plain HTTP/1.0 over esp_transport: icecast / shoutcast streams have no
   Content-Length (esp_http_client stops reading such a body right away)
   and some answer "ICY 200 OK". */
typedef struct { bool tls; char host[64]; int port; char path[320]; } url_t;   /* redirects carry long tokens */

static bool parse_url(const char *u, url_t *o)
{
    if (!strncmp(u, "https://", 8)) { o->tls = true;  u += 8; o->port = 443; }
    else if (!strncmp(u, "http://", 7)) { o->tls = false; u += 7; o->port = 80; }
    else return false;
    const char *slash = strchr(u, '/');
    size_t hl = slash ? (size_t)(slash - u) : strlen(u);
    if (hl == 0 || hl >= sizeof(o->host)) return false;
    memcpy(o->host, u, hl);
    o->host[hl] = 0;
    char *colon = strchr(o->host, ':');
    if (colon) { *colon = 0; o->port = atoi(colon + 1); }
    snprintf(o->path, sizeof(o->path), "%s", slash ? slash : "/");
    return o->port > 0;
}

/* reads the response head into buf; returns its length (after the blank line) or -1 */
static int read_head(esp_transport_handle_t t, char *buf, int max, int *body_start)
{
    int n = 0;
    while (n < max - 1) {
        int r = esp_transport_read(t, buf + n, 1, 8000);     /* byte by byte: the body must stay in the stream */
        if (r <= 0) return -1;
        n++;
        if (n >= 4 && !memcmp(buf + n - 4, "\r\n\r\n", 4)) { buf[n] = 0; *body_start = n; return n; }
        if (n >= 2 && !memcmp(buf + n - 2, "\n\n", 2)) { buf[n] = 0; *body_start = n; return n; }
    }
    return -1;
}

static const char *find_header(const char *head, const char *name)
{
    size_t nl = strlen(name);
    for (const char *p = strchr(head, '\n'); p; p = strchr(p, '\n')) {
        p++;
        if (!strncasecmp(p, name, nl) && p[nl] == ':') {
            p += nl + 1;
            while (*p == ' ') p++;
            return p;
        }
    }
    return NULL;
}

/* streams one connection until it ends or the station changes; false = failed to start */
static bool stream_once(uint32_t gen, const char *start_url, uint8_t *buf)
{
    EXT_RAM_BSS_ATTR static url_t u;                          /* single radio task: static is fine */
    EXT_RAM_BSS_ATTR static char head[1024];
    EXT_RAM_BSS_ATTR static char url[384];
    snprintf(url, sizeof(url), "%s", start_url);
    /* StreamTheWorld's numbered servers (12345.live.streamtheworld.com) change over time.
       Their redirect service always points at a live one, so go through it instead. */
    const char *stw = strstr(url, ".live.streamtheworld.com");
    if (stw) {
        const char *path = strchr(stw, '/');
        const char *mount = path ? strrchr(path, '/') + 1 : NULL;
        if (mount && *mount) {
            char m[96];
            snprintf(m, sizeof(m), "%.*s", (int)strcspn(mount, "?"), mount);
            snprintf(url, sizeof(url), "https://playerservices.streamtheworld.com/api/livestream-redirect/%s", m);
        }
    }

    for (int hop = 0; hop < 5; hop++) {
        if (!parse_url(url, &u)) { set_err("Bad station address"); return false; }
        esp_transport_handle_t t = u.tls ? esp_transport_ssl_init() : esp_transport_tcp_init();
        if (!t) { set_err("Out of memory"); return false; }
        if (u.tls) esp_transport_ssl_crt_bundle_attach(t, esp_crt_bundle_attach);

        bool started = false, redirect = false;
        if (esp_transport_connect(t, u.host, u.port, 8000) < 0) { set_err("Can't connect"); goto done; }
        int len = snprintf(head, sizeof(head),
                           "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: DeskClock/1.5\r\n"
                           "Icy-MetaData: 1\r\nAccept: */*\r\nConnection: close\r\n\r\n", u.path, u.host);
        if (esp_transport_write(t, head, len, 5000) != len) { set_err("Can't connect"); goto done; }

        int body;
        if (read_head(t, head, sizeof(head), &body) < 0) { set_err("No answer from station"); goto done; }
        const char *sp = strchr(head, ' ');
        int status = sp ? atoi(sp + 1) : 0;
        if (status >= 300 && status < 400) {
            const char *loc = find_header(head, "Location");
            if (loc) {
                size_t l = strcspn(loc, "\r\n");
                if (l >= sizeof(url)) l = sizeof(url) - 1;
                memmove(url, loc, l);
                url[l] = 0;
                ESP_LOGI(TAG, "redirect -> %s", url);
                redirect = true;
            } else set_err("Bad redirect");
            goto done;
        }
        if (status != 200) {
            char m[40];
            snprintf(m, sizeof(m), "Stream error (%d)", status);
            set_err(m);
            goto done;
        }
        const char *ct = find_header(head, "Content-Type");
        if (ct && !strncasecmp(ct, "audio/", 6) && !strcasestr_n(ct, "mpeg") && !strcasestr_n(ct, "mp3")) {
            set_err("Not an MP3 stream");
            goto done;
        }

        s_err[0] = 0;
        s_title[0] = 0;
        s_connected = true;
        started = true;
        /* song titles come in metadata blocks every icy-metaint bytes of audio */
        const char *mi = find_header(head, "icy-metaint");
        int metaint = mi ? atoi(mi) : 0, count = 0, meta_left = -1, meta_len = 0;
        static char meta[512];
        while (gen == s_gen) {
            int n = esp_transport_read(t, (char *)buf, CHUNK, 5000);
            if (n < 0) { set_err("Stream ended"); break; }
            if (n == 0) continue;                       /* timeout: try again */
            int pos = 0;
            while (pos < n && gen == s_gen) {
                if (meta_left == 0) {                   /* length byte of a metadata block */
                    meta_left = buf[pos++] * 16;
                    meta_len = 0;
                    if (!meta_left) meta_left = -1;
                    continue;
                }
                if (meta_left > 0) {                    /* metadata text */
                    int k = n - pos < meta_left ? n - pos : meta_left;
                    for (int i = 0; i < k; i++) if (meta_len < (int)sizeof(meta) - 1) meta[meta_len++] = buf[pos + i];
                    pos += k;
                    meta_left -= k;
                    if (!meta_left) { meta[meta_len] = 0; if (gen == s_gen) parse_meta(meta); meta_left = -1; }
                    continue;
                }
                int k = n - pos;                        /* audio */
                if (metaint && k > metaint - count) k = metaint - count;
                int off = 0;
                while (off < k && gen == s_gen)         /* wait for room (the decoder sets the pace) */
                    off += xStreamBufferSend(s_sb, buf + pos + off, k - off, pdMS_TO_TICKS(200));
                pos += k;
                if (metaint && (count += k) >= metaint) { count = 0; meta_left = 0; }
            }
        }
    done:
        s_connected = false;
        esp_transport_close(t);
        esp_transport_destroy(t);
        if (!redirect) return started;
        if (gen != s_gen) return false;
    }
    set_err("Too many redirects");
    return false;
}

static void radio_task(void *arg)
{
    uint8_t *buf = heap_caps_malloc(CHUNK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    while (1) {
        if (s_want < 0) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }

        uint32_t gen = s_gen;
        int st = s_want;
        for (int i = 0; i < 20 && xStreamBufferReset(s_sb) != pdPASS; i++) vTaskDelay(pdMS_TO_TICKS(50));

        net_status_t ns;
        net_get_status(&ns);
        if (!ns.sta_connected) { set_err("No Wi-Fi"); s_want = -1; continue; }

        char url[128];
        snprintf(url, sizeof(url), "%s", settings_ro()->stations[st].url);
        ESP_LOGI(TAG, "station %d: %s", st, url);

        int fails = 0;
        while (gen == s_gen && fails < 3) {
            if (stream_once(gen, url, buf)) fails = 0;   /* worked for a while: reconnect */
            else fails++;
            if (gen == s_gen) vTaskDelay(pdMS_TO_TICKS(1500));
        }
        if (gen == s_gen) s_want = -1;                  /* gave up: the reader ends */
    }
}

/* ---------------- control ---------------- */

bool radio_usable(int st)
{
    if (st >= RADIO_COUNT && st < RADIO_TOTAL) return true;
    return st >= 0 && st < RADIO_COUNT && settings_ro()->stations[st].url[0];
}

const char *radio_name(int st)
{
    if (st >= RADIO_COUNT && st < RADIO_TOTAL) return NOISE_NAMES[st - RADIO_COUNT];
    if (st < 0 || st >= RADIO_COUNT) return "";
    const char *n = settings_ro()->stations[st].name;
    return n[0] ? n : "Station";
}

int radio_noise_kind(void) { return s_station >= RADIO_COUNT ? s_station - RADIO_COUNT : -1; }
const char *radio_title(void) { return s_mode == RM_RADIO && radio_noise_kind() < 0 ? s_title : ""; }

bool radio_sleep_due(void)
{
    if (s_sleep_until && esp_timer_get_time() > s_sleep_until) { radio_stop(); return true; }
    return false;
}

static bool station_ok(int st)
{
    return s_sb && st >= 0 && st < RADIO_COUNT && settings_ro()->stations[st].url[0];
}

bool radio_stream_open(int st)
{
    if (!station_ok(st)) { set_err("No station"); return false; }
    s_err[0] = 0;
    if (s_mode == RM_OFF) s_mode = RM_ALARM;
    if (s_want != st) {
        s_title[0] = 0;                          /* the old station's song title */
        s_gen++;
        s_want = st;
    }
    return true;
}

void radio_stream_close(void)
{
    if (s_mode != RM_ALARM) return;
    s_mode = RM_OFF;
    s_want = -1;
    s_gen++;
}

bool radio_stream_wait(int ms)
{
    int64_t end = esp_timer_get_time() + (int64_t)ms * 1000;
    while (esp_timer_get_time() < end) {
        if (s_want < 0) return false;
        if (xStreamBufferBytesAvailable(s_sb) >= PREBUFFER) return true;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (s_want >= 0) set_err("Station not responding");
    return false;
}

int radio_stream_read(uint8_t *buf, int len)
{
    int64_t stall = 0;
    while (1) {
        if (s_want < 0) return 0;
        if (s_sleep_until && esp_timer_get_time() > s_sleep_until) {   /* sleep timer */
            radio_stop();
            return 0;
        }
        size_t n = xStreamBufferReceive(s_sb, buf, len, pdMS_TO_TICKS(100));
        if (n) return (int)n;
        if (!stall) stall = esp_timer_get_time();
        else if (esp_timer_get_time() - stall > 12 * 1000000LL) {      /* reconnect took too long */
            set_err("Stream lost");
            return 0;
        }
    }
}

void radio_set_playing(bool on) { s_playing = on; }

void radio_audio_ended(void)
{
    s_audio_active = false;
    s_playing = false;
    if (s_mode == RM_RADIO) {                     /* ended by itself (error / sleep timer) */
        s_mode = RM_OFF;
        s_want = -1;
        s_gen++;
        s_sleep_until = 0;
    }
}

void radio_play(int st)
{
    bool noise = st >= RADIO_COUNT && st < RADIO_TOTAL;
    if (!noise && !station_ok(st)) { set_err("No station set"); return; }
    if (!s_sb) return;
    if (s_audio_active && noise != (radio_noise_kind() >= 0)) {   /* web <-> sleep sound: restart the audio */
        radio_stop();
        for (int i = 0; i < 50 && s_audio_active; i++) vTaskDelay(pdMS_TO_TICKS(20));
    }
    s_mode = RM_RADIO;
    if (st != s_station) s_title[0] = 0;
    s_station = st;
    s_err[0] = 0;
    if (noise) { s_want = -1; s_gen++; }
    else radio_stream_open(st);
    if (settings_ro()->radio_last != st) {
        clock_settings_t *c = heap_caps_malloc(sizeof(*c), MALLOC_CAP_SPIRAM);
        if (c) {
            settings_get(c);
            c->radio_last = st;
            settings_set(c);
            free(c);
        }
    }
    if (!s_audio_active) {
        s_audio_active = true;
        audio_radio_start();
    }
}

void radio_stop(void)
{
    if (s_mode != RM_RADIO) return;
    s_mode = RM_OFF;
    s_want = -1;
    s_gen++;
    s_sleep_until = 0;
    s_err[0] = 0;
    audio_radio_stop();
}

bool radio_is_on(void) { return s_mode == RM_RADIO; }
int  radio_station(void) { return s_station; }

const char *radio_status(void)
{
    if (s_mode == RM_RADIO) {
        if (s_playing && (s_connected || radio_noise_kind() >= 0)) return "Playing";
        return s_err[0] ? s_err : "Connecting...";
    }
    return s_err[0] ? s_err : "Stopped";
}

void radio_set_sleep(int minutes)
{
    s_sleep_until = minutes > 0 ? esp_timer_get_time() + (int64_t)minutes * 60 * 1000000LL : 0;
}

int radio_sleep_left(void)
{
    if (!s_sleep_until) return 0;
    int64_t left = s_sleep_until - esp_timer_get_time();
    return left > 0 ? (int)((left + 59999999) / 60000000) : 0;
}

int radio_volume(void) { return s_vol; }

void radio_set_volume(int v)
{
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    s_vol = v;
    audio_set_volume_now(v);
    if (settings_ro()->radio_vol != v) {
        clock_settings_t *c = heap_caps_malloc(sizeof(*c), MALLOC_CAP_SPIRAM);
        if (c) {
            settings_get(c);
            c->radio_vol = v;
            settings_set(c);
            free(c);
        }
    }
}

void radio_init(void)
{
    const clock_settings_t *c = settings_ro();
    s_station = c->radio_last < RADIO_TOTAL ? c->radio_last : 0;
    s_vol = c->radio_vol;
    s_sb = xStreamBufferCreateWithCaps(SB_SIZE, 1, MALLOC_CAP_SPIRAM);
    if (!s_sb) { ESP_LOGE(TAG, "no buffer"); return; }
    if (xTaskCreateWithCaps(radio_task, "radio", 8192, NULL, 4, NULL, MALLOC_CAP_SPIRAM) != pdPASS)
        ESP_LOGE(TAG, "no task");
}
