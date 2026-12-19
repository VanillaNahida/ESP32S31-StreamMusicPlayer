/* cJSON 分配优先使用 PSRAM，减少内部堆压力。 */
#include "internal/os_json_mem.h"

#include <stdlib.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

static const char *TAG = "online";

/*
 * 注意 free 用 heap_caps_free()：它按地址查所属堆区域，既能释放 heap_caps_malloc
 * 的指针，也能释放上面兜底路径的 plain malloc 指针（IDF 里 free() 本身就是它）。
 */
static void *os_json_malloc(size_t sz)
{
    void *p = heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p) {
        return p;
    }
    return malloc(sz);
}

static void os_json_free(void *ptr)
{
    if (ptr) {
        heap_caps_free(ptr);
    }
}

void os_json_use_psram(void)
{
    cJSON_Hooks hooks = {};
    hooks.malloc_fn = os_json_malloc;
    hooks.free_fn = os_json_free;
    cJSON_InitHooks(&hooks);

    ESP_LOGI(TAG, "cJSON 节点内存: PSRAM 优先（internal free=%u psram free=%u）",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}
