/* 在线音乐服务入口。 */
#include "online_service.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "esp_log.h"

#include "internal/os_fs.h"
#include "internal/os_history.h"
#include "internal/os_json_mem.h"
#include "internal/os_login.h"
#include "internal/os_media_cache.h"
#include "internal/os_playlists.h"
#include "internal/os_state.h"

static const char *TAG = "online";

/* init */

esp_err_t online_service_init(void)
{
    if (os_state_ready()) {
        return ESP_OK;
    }
    /* 必须在任何 cJSON 调用之前装 hooks：cJSON 的 malloc/free 是全局函数指针，
     *   装晚了就会"malloc 分配、heap_caps_free 释放"混用。likelist / 歌单详情的
     *   节点海量（3 万首 ≈ 2 MB），不搬 PSRAM 就会把内部 RAM 抽干（见 os_json_mem.cc）。 */
    os_json_use_psram();
    os_mkdir_if_needed(ONLINE_ROOT);
    /*
     * 不再无条件创建 ONLINE_AUDIO_DIR（/sdcard/online/audio）。
     *
     * 正常播放在线歌是纯流式（边下边解），一首歌都不会落到 SD 上；只有
     * "容器不支持流式（m4a/ogg/opus）"或"取流失败"时的兜底下载才需要它
     * —— 那个目录改在真正要下载时按需创建（见 os_media_cache.cc 的
     * online_song_prepare）。于是开机不再在 SD 上留一个空目录，也就没有这里的
     * 历史遗留清扫（曾经还要删老固件写进去的 *.lrc）。
     *
     * 封面/歌词同理（只进 PSRAM）：这两行是给从老固件升上来的卡擦屁股的，
     * 老版本把 cover/ 与 *.lrc 写在 SD 上，留着会白占空间。
     */
    os_wipe_dir(ONLINE_COVER_DIR);
    os_wipe_dir(ONLINE_LRC_DIR);
    os_playlists_nvs_load();
    os_history_nvs_load();
    os_nick_load();           /* 账号昵称：重启后不等网络就能显示"已登录：XX" */
    os_cookie_load();         /* 登录态：从 NVS 恢复（不再依赖 SD 卡），省得界面闪一下未登录 */
    os_state_set_ready();
    ESP_LOGI(TAG, "online service ready: %u playlist id(s)",
             (unsigned)os_state_playlist_count());
    return ESP_OK;
}

/* 查询 */

size_t online_playlist_count(void)
{
    return os_state_playlist_count();
}

const char *online_last_error(void)
{
    return os_state_last_error();
}

const char *online_playlist_id(size_t idx)
{
    return os_state_playlist_id(idx);
}

const char *online_playlist_name(size_t idx)
{
    return os_state_playlist_name(idx);
}

esp_err_t online_playlist_rename(size_t idx, const char *name)
{
    if (idx >= os_state_playlist_count()) {
        return ESP_ERR_INVALID_ARG;
    }
    os_state_playlist_rename(idx, name);
    os_playlists_nvs_save();
    ESP_LOGI(TAG, "playlist '%s' renamed to '%s'", online_playlist_id(idx), online_playlist_name(idx));
    return ESP_OK;
}

/* 缓存清理 */

esp_err_t online_cache_clear(void)
{
    /*
     * SD 上的音频缓存（封面/歌词早已不进 SD）。
     * 这个目录可能不存在：正常流式播放从不创建它，只有兜底下载过才在
     *   （见 online_service_init 的说明）。opendir 失败就是"没有缓存"，正常。
     */
    DIR *d = opendir(ONLINE_AUDIO_DIR);
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (ent->d_name[0] == '.') {
                continue;
            }
            /* 目录名 + '/' + FATFS 最长 255 字节文件名：给够空间，别让编译器担心截断 */
            char path[320];
            snprintf(path, sizeof(path), "%s/%s", ONLINE_AUDIO_DIR, ent->d_name);
            unlink(path);
        }
        closedir(d);
    }
    /* PSRAM 里的封面/歌词缓存 */
    os_media_cache_clear();
    return ESP_OK;
}
