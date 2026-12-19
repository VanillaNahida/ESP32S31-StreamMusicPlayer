/* 搜索历史（NVS，最多 10 条，新的在最前，按关键词去重） */
#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 从 NVS 读 `shn` + `sh0..sh9` 到内存表（init 里调一次） */
void os_history_nvs_load(void);

#ifdef __cplusplus
}
#endif
