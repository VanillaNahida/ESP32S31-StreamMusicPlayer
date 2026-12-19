/* 播放器页的红心（"我喜欢的音乐"） */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* LVGL 任务：每个 tick 调一次（幂等） */
void music_like_tick(void);

/* 点击红心：加/取消喜欢（当前曲目不是在线曲目时什么也不做） */
void music_like_toggle(void);

#ifdef __cplusplus
}
#endif
