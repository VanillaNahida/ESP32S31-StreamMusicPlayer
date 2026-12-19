/* 歌单的 NVS 列表 + 抓取 + 落盘编排 */
#pragma once

#include <stddef.h>

#include "esp_err.h"
#include "online_service.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 从 NVS 读 `n` + `id0..id7` + `nm0..nm7` 到内存表（init 调用一次） */
void os_playlists_nvs_load(void);
/* 全量重写 NVS（多余键 erase 掉）后 commit */
void os_playlists_nvs_save(void);

#ifdef __cplusplus
}
#endif
