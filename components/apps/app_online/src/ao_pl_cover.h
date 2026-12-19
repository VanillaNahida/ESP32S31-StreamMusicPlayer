/* 后台加载歌单封面，结果只应用到对应歌单。 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

#include "online_service.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 闲置多久之后释放（毫秒）。取 60 s：翻回上一个歌单时通常还是热的，又不至于常驻 */
#define AO_PL_COVER_IDLE_MS  (60 * 1000)

/* 新图贴好之后的回调（LVGL 任务上下文）：页面在这里把 dsc 设给 lv_image */
typedef void (*ao_pl_cover_notify_t)(void);
void ao_pl_cover_set_notify(ao_pl_cover_notify_t cb);

/*
 * 选出"要显示哪首歌的封面"。
 *   song == NULL → 不需要封面（例如视频/歌单还没有数据）
 *   同一首不会重复请求；缓存命中时什么都不做（只是刷新 last_use）。
 */
void ao_pl_cover_want(const online_song_t *song, uint32_t now);

/* 当前可用的封面描述符（没解好/已被释放时返回 NULL） */
const lv_image_dsc_t *ao_pl_cover_dsc(void);

/* 正在显示的这张属于哪首歌（0 = 没有）；页面据此决定要不要换 src */
int ao_pl_cover_current_id(void);

/*
 * "现在屏上还在用它"——详情页打开期间必须 hold(true)：
 * 否则闲置计时会在用户盯着封面看的时候把图收走（页面上会突然变回占位渐变色）。
 * 退出详情（回列表）时 hold(false)，闲置计时从那一刻重新开始。
 */
void ao_pl_cover_hold(bool on);

/* 200 ms 轮询里调：取工作线程结果 → 上屏；按需拉起下一次；闲置则释放 */
void ao_pl_cover_tick(uint32_t now);

/* 页面销毁：作废在途请求 + 立刻释放缓存（下次进页面重新抓） */
void ao_pl_cover_release_all(void);

#ifdef __cplusplus
}
#endif
