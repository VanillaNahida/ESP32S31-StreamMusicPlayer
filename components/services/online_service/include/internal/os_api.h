/* 自建网易云 API 请求与凭证处理。 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"

#include "internal/os_account.h"   /* NET_BASE_* / NET_NVS_* */

#ifdef __cplusplus
extern "C" {
#endif

/* 响应可能合并多个 Set-Cookie，须为完整登录凭证预留空间。 */
#define NET_COOKIE_MAX    4096
#define NET_COOKIE_SEND   2048

/*
 * JSON 响应上限。
 * 64 KB → 512 KB（2026-10 修"每日推荐加载失败"）：/recommend/songs 走的是
 *   `/api/v3/discovery/recommend/songs`，返回的每首歌对象都巨大（ar/al/privileges…），
 *   30 首就轻松几百 KB，64 KB 直接被判"响应过大"而失败（sink 是按需增长到 limit，
 *   所以平时不占内存）。
 */
#define NET_JSON_MAX      (512 * 1024)

/*
 * 拼 base + path 发 GET，返回 JSON 文本（调用方 free）。
 * with_cookie = true 时加两个请求头（账号类接口全部要它）：
 *   Authorization: Bearer <CONFIG_ONLINE_NETEASE_API_TOKEN>
 *   X-Netease-Cookie: <online_netease_cookie() 的压缩串>
 * 401/403 = key 不对或被拒；HTTP 400 且 msg 提到 cookie → 又变回查询串了。
 */
esp_err_t os_net_api_get_ex(const char *path, bool with_cookie, char **out_json);
esp_err_t os_net_api_get(const char *path, char **out_json);

#ifdef __cplusplus
}
#endif
