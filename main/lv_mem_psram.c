/*
 * LVGL memory in PSRAM (LV_USE_CUSTOM_MALLOC).
 * LVGL's own 64 KB heap used to sit in internal RAM, which is needed for
 * DMA buffers, task stacks, Wi-Fi and the web server. Widgets and styles
 * work fine from the 8 MB PSRAM.
 */
#include "lvgl.h"
#include "esp_heap_caps.h"

#define CAPS_PSRAM (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#define CAPS_ANY   (MALLOC_CAP_8BIT)

void lv_mem_init(void) {}
void lv_mem_deinit(void) {}

lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes) { (void)mem; (void)bytes; return NULL; }
void lv_mem_remove_pool(lv_mem_pool_t pool) { (void)pool; }

void *lv_malloc_core(size_t size)
{
    void *p = heap_caps_malloc(size, CAPS_PSRAM);
    return p ? p : heap_caps_malloc(size, CAPS_ANY);
}

void *lv_realloc_core(void *p, size_t new_size)
{
    void *n = heap_caps_realloc(p, new_size, CAPS_PSRAM);
    return n ? n : heap_caps_realloc(p, new_size, CAPS_ANY);
}

void lv_free_core(void *p) { heap_caps_free(p); }

void lv_mem_monitor_core(lv_mem_monitor_t *mon_p)
{
    lv_memzero(mon_p, sizeof(*mon_p));
    mon_p->total_size = heap_caps_get_total_size(CAPS_PSRAM);
    mon_p->free_size = heap_caps_get_free_size(CAPS_PSRAM);
    mon_p->free_biggest_size = heap_caps_get_largest_free_block(CAPS_PSRAM);
}

lv_result_t lv_mem_test_core(void) { return LV_RESULT_OK; }
