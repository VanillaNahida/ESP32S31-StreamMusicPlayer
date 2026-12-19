/* 在线搜索和结果解析。 */
#include "internal/os_search.h"

#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <string.h>

#include "esp_log.h"

#include "internal/os_api.h"
#include "internal/os_fs.h"
#include "internal/os_json.h"
#include "internal/os_pl_format.h"
#include "internal/os_state.h"
#include "internal/os_util.h"

static const char *TAG = "online";

/* 本地兜底：在所有已保存歌单里按子串找（不需要网络） */
esp_err_t os_search_local(const char *keyword, online_song_t **out, size_t *count, size_t max,
                          online_song_t *acc)
{
    size_t n = 0;
    for (size_t p = 0; p < os_state_playlist_count() && n < max; p++) {
        const char *pid = os_state_playlist_id(p);
        if (!pid) {
            continue;
        }
        uint32_t hdr_count = 0;
        FILE *f = os_pl_open_for_scan(pid, &hdr_count);
        if (!f) {
            continue;
        }
        for (uint32_t i = 0; i < hdr_count && n < max; i++) {
            online_rec_t rec = {};
            if (!os_pl_read_record(f, &rec)) {
                break;
            }
            if (!rec.title[0]) {
                continue;
            }
            if (strcasestr(rec.title, keyword) || strcasestr(rec.artist, keyword)) {
                online_song_t *s = &acc[n];
                os_pl_rec_to_song(&rec, s);
                n++;
            }
        }
        fclose(f);
    }
    if (n == 0) {
        return ESP_ERR_NOT_FOUND;
    }
    *out = acc;
    *count = n;
    ESP_LOGI(TAG, "local search '%s': %u hit(s)", keyword, (unsigned)n);
    return ESP_OK;
}

/*
 * 打一次搜索接口，把 songs[] 填进 acc。
 *
 * 鉴权是中间件自己的 `Authorization: Bearer <API Key>`（net_auth_hdr()，
 * 值来自 CONFIG_ONLINE_NETEASE_API_TOKEN），与网易云 CK 无关 ——
 * 所以未登录也能搜（只是结果不带个性化）；登录了就把 CK 一起捎上（X-Netease-Cookie），
 * 服务端会按账号返回更准的结果。
 */
static esp_err_t search_one(const char *path, size_t max, online_song_t *acc, size_t *out_n)
{
    *out_n = 0;
    char *json = NULL;
    const esp_err_t err = os_net_api_get_ex(path, true, &json);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "search GET %s failed: %s", path, esp_err_to_name(err));
        return err;
    }
    cJSON *root = cJSON_Parse(json);
    free(json);
    if (!root) {
        ESP_LOGW(TAG, "search: bad JSON");
        return ESP_ERR_INVALID_RESPONSE;
    }
    /* /cloudsearch 与 /search 都是 {"result":{"songs":[…]}}，os_pick_array 都认 */
    const cJSON *arr = os_pick_array(root, "songs");
    const esp_err_t ret = os_fill_songs(arr, acc, max, out_n);
    cJSON_Delete(root);
    return ret;
}

/*
 * 搜索歌曲：① `/cloudsearch`（新格式，带封面）→ ② `/search`（老格式兜底）
 *          → ③ 扫本地已保存歌单。
 */
esp_err_t online_search(const char *keyword, online_song_t **out, size_t *count, size_t max)
{
    if (!keyword || !out || !count || max == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    *out = NULL;
    *count = 0;

    online_song_t *acc = (online_song_t *)os_psram_alloc(max * sizeof(online_song_t));
    if (!acc) {
        return ESP_ERR_NO_MEM;
    }

    if (online_has_network()) {
        char enc[192];
        os_url_encode(keyword, enc, sizeof(enc));
        const unsigned limit = (max > 50) ? 50U : (unsigned)max;   /* 50 条足够 UI 翻 */

        /* ① /cloudsearch：新格式（ar[] / al.picUrl / dt），搜索结果自带封面 */
        char path[320];
        int n = snprintf(path, sizeof(path), "/cloudsearch?keywords=%s&type=1&limit=%u",
                         enc, limit);
        if (n > 0 && n < (int)sizeof(path)) {
            size_t got = 0;
            if (search_one(path, max, acc, &got) == ESP_OK && got > 0) {
                *out = acc;
                *count = got;
                ESP_LOGI(TAG, "search '%s': %u hit(s) from cloudsearch", keyword,
                         (unsigned)got);
                return ESP_OK;
            }
        }

        /* ② /search：老格式（artists[]，album 里没有 picUrl → 封面要靠 /song/detail 补） */
        n = snprintf(path, sizeof(path), "/search?keywords=%s&type=1&limit=%u", enc, limit);
        if (n > 0 && n < (int)sizeof(path)) {
            size_t got = 0;
            if (search_one(path, max, acc, &got) == ESP_OK && got > 0) {
                *out = acc;
                *count = got;
                ESP_LOGI(TAG, "search '%s': %u hit(s) from search", keyword, (unsigned)got);
                return ESP_OK;
            }
        }
        ESP_LOGW(TAG, "server search '%s' returned nothing, fallback to local", keyword);
    }

    const esp_err_t ret = os_search_local(keyword, out, count, max, acc);
    if (ret != ESP_OK) {
        free(acc);
    }
    return ret;
}
