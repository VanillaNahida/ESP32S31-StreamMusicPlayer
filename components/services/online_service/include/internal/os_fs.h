/* 依赖 ESP-IDF / PSRAM / 文件系统的"小工具" */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 优先 heap_caps_malloc(SPIRAM)，失败退回内部 RAM malloc（PSRAM 没起来时兜底） */
void *os_psram_alloc(size_t n);

/* stat 判"是普通文件且 ≥ min_size" */
bool os_file_ok(const char *path, size_t min_size);

/* 目录不存在才 mkdir(0777)；存在但不是目录算失败 */
esp_err_t os_mkdir_if_needed(const char *path);

/* 删掉一个目录里的全部内容，并尝试 rmdir（清理历史遗留的 cover/、lrc/ 目录） */
void os_wipe_dir(const char *dir);

/* 当前网络是否可用（WiFi 拿到 IP）——在线功能的前置条件 */
bool online_has_network(void);

#ifdef __cplusplus
}
#endif
