/* 播放器页背景图（assets/player_background.jpg） */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 起一次后台解码任务（幂等）。开机时调，进播放器页就是现成的，不用等几百毫秒 */
void music_player_bg_start(void);

/* 把（已经解好的）背景图贴到这个 screen 上；图还没好就只记下来，
 * 解好那一刻解码任务会自己补贴（LVGL 操作都在锁内做）。 */
void music_player_bg_attach(lv_obj_t *scr);

#ifdef __cplusplus
}
#endif
