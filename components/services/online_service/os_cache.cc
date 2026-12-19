/* 通用 LRU 字节缓存容器（逐字照搬原 161–230 行） */
#include "internal/os_cache.h"

#include <stdlib.h>

#include "esp_timer.h"

void os_cache_free_slot(os_cache_t *e)
{
    if (e->data) {
        free(e->data);
    }
    e->id      = 0;
    e->data    = NULL;
    e->len     = 0;
    e->last_ms = 0;
}

os_cache_t *os_cache_find(os_cache_t *tab, size_t n, uint32_t id)
{
    for (size_t i = 0; i < n; i++) {
        if (tab[i].id == id && tab[i].data) {
            tab[i].last_ms = (uint32_t)esp_timer_get_time() / 1000u;
            return &tab[i];
        }
    }
    return NULL;
}

/* 找一个空槽；没有就淘汰最旧的一个（LRU） */
os_cache_t *os_cache_slot(os_cache_t *tab, size_t n, size_t *bytes)
{
    size_t oldest = n;
    uint32_t oldest_ms = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        if (!tab[i].data) {
            return &tab[i];
        }
        if (tab[i].last_ms < oldest_ms) {
            oldest_ms = tab[i].last_ms;
            oldest    = i;
        }
    }
    if (oldest < n) {
        *bytes -= tab[oldest].len;
        os_cache_free_slot(&tab[oldest]);
        return &tab[oldest];
    }
    return NULL;
}

/* 插入后由缓存接管 data。超出字节预算时若反复选中空槽，淘汰循环可能无法推进。 */
void os_cache_put(os_cache_t *tab, size_t n, size_t *bytes, size_t cap_bytes,
                  uint32_t id, uint8_t *data, size_t len)
{
    if (!data || len == 0) {
        free(data);
        return;
    }
    os_cache_t *e = os_cache_slot(tab, n, bytes);
    if (!e) {
        free(data);
        return;
    }
    e->id      = id;
    e->data    = data;
    e->len     = len;
    e->last_ms = (uint32_t)esp_timer_get_time() / 1000u;
    *bytes += len;
    /* 总量超限：从最旧开始扔，直到装得下 */
    while (*bytes > cap_bytes) {
        os_cache_t *old = os_cache_slot(tab, n, bytes);
        if (!old || old == e) {
            break;
        }
    }
}

void os_cache_reset(os_cache_t *tab, size_t n, size_t *bytes)
{
    for (size_t i = 0; i < n; i++) {
        os_cache_free_slot(&tab[i]);
    }
    *bytes = 0;
}
