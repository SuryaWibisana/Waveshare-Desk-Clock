#include "eventlog.h"
#include "clocksave.h"

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_heap_caps.h"
#include "esp_core_dump.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define MAGIC 0x10C10C5Au

#if CONFIG_SPIRAM_ALLOW_NOINIT_SEG_EXTERNAL_MEMORY
#define LOG_SIZE (16 * 1024)
#define LOG_ATTR EXT_RAM_NOINIT_ATTR        /* PSRAM: survives restarts and crashes */
#else
#define LOG_SIZE 1536
#define LOG_ATTR RTC_NOINIT_ATTR            /* small fallback */
#endif

typedef struct {
    uint32_t magic;
    uint32_t head;                           /* next write position */
    uint32_t len;                            /* bytes used */
    uint32_t check;
    char     buf[LOG_SIZE];
} ring_t;

static LOG_ATTR ring_t s_ring;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t s_fmt_lock;
static vprintf_like_t s_prev;
static char s_line[224];                     /* formatting buffer (under s_fmt_lock) */

static uint32_t check_of(void) { return s_ring.magic ^ s_ring.head ^ (s_ring.len * 31u) ^ 0xA5A5A5A5u; }

static void put(const char *s, size_t n)
{
    portENTER_CRITICAL(&s_mux);
    for (size_t i = 0; i < n; i++) {
        s_ring.buf[s_ring.head] = s[i];
        s_ring.head = (s_ring.head + 1) % LOG_SIZE;
    }
    s_ring.len = s_ring.len + n > LOG_SIZE ? LOG_SIZE : s_ring.len + n;
    s_ring.check = check_of();
    portEXIT_CRITICAL(&s_mux);
}

/* "11-30 15:36:02 " when the time is known, "+12.3s " (uptime) before that */
static int stamp(char *b, size_t n)
{
    if (clocksave_trusted()) {
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        return (int)strftime(b, n, "%m-%d %H:%M:%S ", &tm);
    }
    int64_t ms = esp_timer_get_time() / 1000;
    return snprintf(b, n, "+%lld.%llds ", ms / 1000, (ms % 1000) / 100);
}

static void add_line(const char *text)
{
    char ts[24];
    int t = stamp(ts, sizeof(ts));
    put(ts, t);
    size_t n = strlen(text);
    while (n && (text[n - 1] == '\n' || text[n - 1] == '\r')) n--;
    put(text, n);
    put("\n", 1);
}

void elog(const char *fmt, ...)
{
    if (!s_fmt_lock || xSemaphoreTake(s_fmt_lock, pdMS_TO_TICKS(20)) != pdTRUE) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_line, sizeof(s_line), fmt, ap);
    va_end(ap);
    add_line(s_line);
    xSemaphoreGive(s_fmt_lock);
}

/* every ESP_LOGW / ESP_LOGE also goes into the device log */
static int log_hook(const char *fmt, va_list ap)
{
    if (s_fmt_lock && xSemaphoreTake(s_fmt_lock, 0) == pdTRUE) {
        va_list c;
        va_copy(c, ap);
        vsnprintf(s_line, sizeof(s_line), fmt, c);
        va_end(c);
        const char *p = s_line;
        if (*p == '\033') { while (*p && *p != 'm') p++; if (*p) p++; }   /* colour code */
        if ((p[0] == 'E' || p[0] == 'W') && p[1] == ' ' && p[2] == '(') {
            /* drop the "(12345) " uptime: the log has its own time stamp */
            const char *q = strchr(p, ')');
            char lvl = p[0];
            if (q) p = q + 2;
            char *end = strchr(p, '\033');
            if (end) *end = 0;
            char tmp[8] = { lvl, ' ', 0 };
            char ts[24];
            int t = stamp(ts, sizeof(ts));
            put(ts, t);
            put(tmp, 2);
            size_t n = strlen(p);
            while (n && (p[n - 1] == '\n' || p[n - 1] == '\r')) n--;
            put(p, n);
            put("\n", 1);
        }
        xSemaphoreGive(s_fmt_lock);
    }
    return s_prev ? s_prev(fmt, ap) : vprintf(fmt, ap);
}

static const char *reset_text(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_POWERON:   return "power on";
    case ESP_RST_SW:        return "restart";
    case ESP_RST_PANIC:     return "CRASH (panic)";
    case ESP_RST_INT_WDT:   return "CRASH (interrupt watchdog)";
    case ESP_RST_TASK_WDT:  return "CRASH (task watchdog)";
    case ESP_RST_WDT:       return "CRASH (watchdog)";
    case ESP_RST_DEEPSLEEP: return "woke from shut-down (USB)";
    case ESP_RST_BROWNOUT:  return "power dip (brownout)";
    case ESP_RST_EXT:       return "reset pin";
    default:                return "unknown";
    }
}

/* crash report from the previous run (needs the coredump partition) */
static void log_core_dump(void)
{
#if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH && CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF
    if (esp_core_dump_image_check() != ESP_OK) return;
    esp_core_dump_summary_t *s = heap_caps_malloc(sizeof(*s), MALLOC_CAP_SPIRAM);
    if (s && esp_core_dump_get_summary(s) == ESP_OK) {
        char bt[160] = "";
        int o = 0;
        for (uint32_t i = 0; i < s->exc_bt_info.depth && o < (int)sizeof(bt) - 12; i++)
            o += snprintf(bt + o, sizeof(bt) - o, " 0x%08lx", (unsigned long)s->exc_bt_info.bt[i]);
        elog("Crash report: task '%s' at PC 0x%08lx, cause %lu, addr 0x%08lx",
             s->exc_task, (unsigned long)s->exc_pc,
             (unsigned long)s->ex_info.exc_cause, (unsigned long)s->ex_info.exc_vaddr);
        elog("Backtrace:%s%s", bt, s->exc_bt_info.corrupted ? " (corrupted)" : "");
    }
    free(s);
    esp_core_dump_image_erase();
#endif
}

void elog_init(void)
{
    if (s_ring.magic != MAGIC || s_ring.head >= LOG_SIZE || s_ring.len > LOG_SIZE || s_ring.check != check_of()) {
        memset(&s_ring, 0, sizeof(s_ring));
        s_ring.magic = MAGIC;
        s_ring.check = check_of();
    }
    s_fmt_lock = xSemaphoreCreateMutex();
    s_prev = esp_log_set_vprintf(log_hook);

    const esp_partition_t *run = esp_ota_get_running_partition();
    elog("=== Start v%s (%s), reason: %s", esp_app_get_description()->version,
         run ? run->label : "?", reset_text(esp_reset_reason()));

    /* went back to this version? say which one failed */
    const esp_partition_t *bad = esp_ota_get_last_invalid_partition();
    esp_app_desc_t d;
    if (bad && esp_ota_get_partition_description(bad, &d) == ESP_OK)
        elog("Update to v%s was rolled back - this is the previous version", d.version);

    log_core_dump();
}

size_t elog_read(char *out, size_t max)
{
    if (!max) return 0;
    portENTER_CRITICAL(&s_mux);
    size_t n = s_ring.len < max - 1 ? s_ring.len : max - 1;
    size_t start = (s_ring.head + LOG_SIZE - n) % LOG_SIZE;
    for (size_t i = 0; i < n; i++) out[i] = s_ring.buf[(start + i) % LOG_SIZE];
    portEXIT_CRITICAL(&s_mux);
    out[n] = 0;
    /* start at a line boundary when the ring has wrapped */
    if (n == max - 1 || n == LOG_SIZE) {
        char *nl = strchr(out, '\n');
        if (nl) { size_t k = nl + 1 - out; memmove(out, nl + 1, n - k + 1); n -= k; }
    }
    return n;
}

void elog_clear(void)
{
    portENTER_CRITICAL(&s_mux);
    s_ring.head = s_ring.len = 0;
    s_ring.check = check_of();
    portEXIT_CRITICAL(&s_mux);
}
