/* 在线队列和曲目加载。 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "online_service.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 丢掉"已准备好、还没起播"的在线结果（封面/歌词缓冲一并释放）。
 * 只在 LVGL 任务里调（缓冲由工作线程发布、LVGL 任务独占释放）。 */
void music_online_discard_ready(void);

/* 释放"托管中且已不是当前队列"的旧在线数组 */
void music_online_owned_drop(void);

/*
 * 起一个在线准备任务（LVGL 任务里调；解析 302 / 下载兜底 + HTTP+TLS 不能放在 LVGL 任务里）。
 * 内部只在"有请求（on_req >= 0）且没有线程在跑"时才会真的起飞。
 */
void music_online_prepare_kick(void);

/* 当前是否有一个准备任务在跑（决定要不要给用户弹"缓冲中，请稍后..."） */
bool music_online_busy(void);

/*
 * 在线切歌的"界面先行"：把播放器页切成目标歌曲（标题/歌手/封面占位/歌词清空/进度归零）。
 * 不碰播放器：停旧歌由调用方负责。
 */
void music_online_switch_ui_to(int idx);

/*
 * 起播一首在线歌（LVGL 任务上下文）：uri 取 music_state.on_stream
 * （https 流地址 或 下载兜底缓存路径，audio_service_play_uri() 两种都认）。
 */
void music_online_start_track(int idx);

/*
 * 播放地址过期 → 重新解析一次地址（LVGL 任务上下文）。
 * 返回 true = 已经发起刷新（调用方不要跳下一首，等 ready 重放这首）。
 */
bool music_online_url_refresh(void);

/*
 * 在线音乐 app 的入口（实现对外 API app_music_play_online）。
 * 必须在 LVGL 任务上下文调用。
 */
void music_online_play(const online_song_t *songs, size_t count, size_t idx);

/*
 * 当前曲目是不是在线曲目；是的话把它的歌曲 id（十进制字符串）写进 out 并返回 true。
 *
 * 给"红心"用：本地曲目没有网易云 id，收藏按钮要据此隐藏。
 * 纯查表，任何任务都能调（只读 music_state 与 on_songs）。
 */
bool music_online_current_id(char *out, size_t cap);

/*
 * 当前在线曲目属于哪个音源（ONLINE_SRC_NETEASE / ONLINE_SRC_QQ）。
 * 红心要按它选接口：网易云 /like，QQ 是 songlist/add_songs?dirid=201。
 * 不在线曲目时返回 ONLINE_SRC_NETEASE（调用方本来就会先问 current_id）。
 */
uint8_t music_online_current_src(void);

/* 在线队列所有权交接（实现对外 API app_music_online_detach） */
void music_online_detach(const online_song_t *songs);

#ifdef __cplusplus
}
#endif
