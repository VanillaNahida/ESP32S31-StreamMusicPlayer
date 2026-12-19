/* 在线服务内部共享状态和平台配置。 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "online_service.h"   /* ONLINE_MAX_PLAYLISTS / ONLINE_ID_MAX / ONLINE_NAME_MAX */

#ifdef __cplusplus
extern "C" {
#endif

/* 路径与文件名 */
#define ONLINE_ROOT        "/sdcard/online"
#define ONLINE_AUDIO_DIR   ONLINE_ROOT "/audio"
/* 历史遗留（不再写入，只在 init 时清理）： */
#define ONLINE_COVER_DIR   ONLINE_ROOT "/cover"
#define ONLINE_LRC_DIR     ONLINE_ROOT "/lrc"
#define ONLINE_PL_FMT      ONLINE_ROOT "/pl_%s.bin"

/* NVS 键名 */
#define NVS_NS             "online"
#define NVS_KEY_CNT        "n"
#define NVS_KEY_ID_FMT     "id%d"      /* id0..id7 */
/* 歌单显示名（用户可重命名；空 = 还没起过名，UI 就显示 ID 或抓到的歌单名） */
#define NVS_KEY_NAME_FMT   "nm%d"      /* nm0..nm7 */
/* 搜索历史（最多 ONLINE_HISTORY_MAX 条，新的在最前，按关键词去重） */
#define NVS_KEY_SH_CNT     "shn"
#define NVS_KEY_SH_FMT     "sh%d"      /* sh0..sh9 */
/* 已登录账号昵称（重启后立刻能显示，不用等网络往返） */
#define NVS_KEY_NICK       "nick"
/* 已登录账号头像 URL（profile.avatarUrl；重启后立刻能显示） */
#define NVS_KEY_AVATAR     "avatar"
/* 已登录账号 uid（/likelist 必填；同上，省掉开机那次 /user/account 往返） */
#define NVS_KEY_UID        "uid"
/* 网易云登录凭证：扫码 803 响应里的完整原始 cookie（NVS blob，内容含结尾 '\0'） */
#define NVS_KEY_NET_COOKIE "netck"

/* 两个平台共用自建 API 服务，QQ 接口使用 /qq 前缀。 */
#define API_PATH_LYRIC       "/lyric?id=%u"
#define API_PATH_SONG_DETAIL "/song/detail?ids=%u"

/* init 幂等标志 */
bool os_state_ready(void);
void os_state_set_ready(void);

/* ---------------------------------------------------------------- 歌单 ID 表
 * 读写都在这一层收敛：其它 .cc 不再直接摸 s_ids/s_names/s_id_count。 */
size_t os_state_playlist_count(void);
const char *os_state_playlist_id(size_t idx);          /* 越界 NULL */
const char *os_state_playlist_name(size_t idx);        /* 越界 NULL；没起名 = 空串 */

/* 改显示名（NULL/空串 = 清除自定义名）；越界什么都不做 */
void os_state_playlist_rename(size_t idx, const char *name);

/* 追加一个歌单 ID（表满返回 false，不写任何东西） */
bool os_state_playlist_append(const char *id);

/* 从表里删掉下标 idx 的那一条（后面元素前移；名字跟着挪） */
void os_state_playlist_remove_at(size_t idx);

/* 在已保存 ID 里线性查下标（跨整张表的原始比较），找不到 -1 */
int os_state_playlist_index(const char *id);

/* NVS 读取专用：整表清空重填 */
void os_state_playlist_reset(void);
/* NVS 读取专用：追加一条（id 非空才计入），成功写进 out 缓冲；返回是否写入了 */
bool os_state_playlist_load_one(const char *id, const char *name);

/* ---------------------------------------------------------------- last_err
 * 最近一次失败的可读原因（给 UI 的 Toast 用；空串 = 没失败过）。
 * 跨任务覆盖、无锁 —— 与拆分前 s_last_err 的语义完全一致。 */
void        os_state_set_last_error(const char *msg);
const char *os_state_last_error(void);          /* NULL = 没失败过 */

#ifdef __cplusplus
}
#endif
