/* 位图字体通过 fonts 分区映射。先初始化，再使用字体及其回退链。 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 主字体 + 日文 fallback 链的可写包装。用法与普通 lv_font_t 完全一样。 */
extern lv_font_t ui_font_text;

/*
 * 22 px 大标题字体（播放器歌名 / 歌词当前行 / 歌单名 / 账号昵称）。
 *
 * 只有 GB2312 第一级汉字（3755）+ 区 1~9 符号标点 + ASCII，4 bpp ——
 * 全量 GB2312 在 22 px 下要 1.7 MB，放不进 fonts 分区（2.75 MB 要装五个字体）。
 * fallback 指向 ui_font_text：第一级之外的字落到 16 px 同一个字，
 * 只是小一号、不会变方框 —— 这是"敢只收第一级"的前提。
 *
 * 与 ui_font_text 一样，必须先 ui_font_init() 再给任何标签用。
 */
extern lv_font_t ui_font_title22;

/* 建好 fonts 分区映射 + fallback 链。幂等；必须在创建任何标签之前调用一次。 */
void ui_font_init(void);

/* 字体是否从 fonts 分区加载成功（false = 正在用 LVGL 默认字体兜底）。 */
bool ui_font_is_ready(void);

#ifdef __cplusplus
}
#endif
