#include "health.h"
#include "web_server.h"

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_ota_ops.h"
#include "eventlog.h"

static const char *TAG = "health";

#define CRASH_LIMIT        3
#define STABLE_US          (120LL * 1000 * 1000)   /* boot counts as good after 2 min */
#define CONFIRM_MIN_US     (20LL * 1000 * 1000)    /* new firmware confirmed once the dashboard runs, after 20 s */
#define CONFIRM_MAX_US     (90LL * 1000 * 1000)    /* ... or rolled back if it still doesn't after 90 s */
#define LOW_MEM_BYTES      (12 * 1024)
#define CHECK_PERIOD_US    (5LL * 1000 * 1000)
#define MAGIC              0xC10C5AFEu

/* survives software resets and crashes, not power loss */
static RTC_NOINIT_ATTR uint32_t s_magic;
static RTC_NOINIT_ATTR uint32_t s_crashes;

static bool s_safe;
static bool s_low;
static bool s_confirmed_done;
static esp_timer_handle_t s_timer;

static bool crash_reset(esp_reset_reason_t r)
{
    return r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT;
}

bool health_boot(void)
{
    if (s_magic != MAGIC) {
        s_magic = MAGIC;
        s_crashes = 0;
    }
    esp_reset_reason_t r = esp_reset_reason();
    if (crash_reset(r)) s_crashes++;
    else if (r == ESP_RST_POWERON) s_crashes = 0;

    s_safe = s_crashes >= CRASH_LIMIT;
    if (s_safe) {
        ESP_LOGE(TAG, "SAFE MODE after %lu crashes in a row", (unsigned long)s_crashes);
    }
    else if (s_crashes) ESP_LOGW(TAG, "Restarted after a crash (%lu in a row)", (unsigned long)s_crashes);
    return s_safe;
}

static bool ota_pending(void)
{
    esp_ota_img_states_t st;
    const esp_partition_t *run = esp_ota_get_running_partition();
    return run && esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY;
}

static void check_cb(void *arg)
{
    int64_t up = esp_timer_get_time();
    s_low = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < LOW_MEM_BYTES;

    if (up >= STABLE_US && s_crashes) {
        s_crashes = 0;                      /* ran long enough: not a crash loop */
        ESP_LOGI(TAG, "Stable - crash counter cleared");
    }

    if (!s_confirmed_done && up >= CONFIRM_MIN_US) {
        bool good = web_server_running() && !s_safe;
        if (!ota_pending()) {
            s_confirmed_done = true;
        } else if (good) {
            s_confirmed_done = true;
            esp_ota_mark_app_valid_cancel_rollback();
            elog("New firmware confirmed (dashboard up after %lld s)", up / 1000000);
        } else if (up >= CONFIRM_MAX_US) {
            s_confirmed_done = true;
            ESP_LOGE(TAG, "New firmware unhealthy (%s) - rolling back",
                     s_safe ? "safe mode after crashes" : "dashboard didn't start");
            esp_ota_mark_app_invalid_rollback_and_reboot();
        }
    }
}

/* A restart / shut-down the user asks for is not a failure of new firmware:
   confirm it first (if it runs fine), or the bootloader would roll it back. */
void health_user_restart(const char *why)
{
    elog("%s", why);
    if (ota_pending() && web_server_running() && !s_safe) {
        esp_ota_mark_app_valid_cancel_rollback();
        elog("New firmware confirmed before the %s", "restart");
    }
}

static void on_restart(void)
{
    if (ota_pending() && web_server_running() && !s_safe) esp_ota_mark_app_valid_cancel_rollback();
}

void health_start(void)
{
    esp_register_shutdown_handler(on_restart);   /* every software restart */
    const esp_timer_create_args_t a = { .callback = check_cb, .name = "health" };
    esp_timer_create(&a, &s_timer);
    esp_timer_start_periodic(s_timer, CHECK_PERIOD_US);
}

bool health_safe_mode(void) { return s_safe; }
bool health_low_mem(void)   { return s_low; }
uint32_t health_int_free(void) { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL); }
uint32_t health_int_min(void)  { return heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL); }

const char *health_ota_state(void)
{
    esp_ota_img_states_t st;
    const esp_partition_t *run = esp_ota_get_running_partition();
    if (!run || esp_ota_get_state_partition(run, &st) != ESP_OK) return "-";
    return st == ESP_OTA_IMG_PENDING_VERIFY ? "testing" : "confirmed";
}
