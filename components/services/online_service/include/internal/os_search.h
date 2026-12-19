/* 在线搜索（服务端 + 本地兜底） */
#pragma once

#include <stddef.h>

#include "online_service.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 本地兜底：在所有已保存歌单里按子串找（不需要网络）。
 * 命中时 *out = acc（调用方给的缓冲，所有权仍归调用方），否则返回错误码。 */
esp_err_t os_search_local(const char *keyword, online_song_t **out, size_t *count,
                          size_t max, online_song_t *acc);

#ifdef __cplusplus
}
#endif
