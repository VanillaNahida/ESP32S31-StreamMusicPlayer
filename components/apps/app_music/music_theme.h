/* 从封面提取播放器配色。 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 没有封面（或封面是纯黑白灰）时的默认主题色：亮蔚蓝 */
#define MUSIC_THEME_DEFAULT_RGB 0x4A9EFF

/*
 * 从 RGB565 像素里挑一个"能当强调色"的主色（0xRRGGBB）。
 *
 * 做法：HSV 24 段色相直方图（按饱和度×亮度加权），丢掉近黑/近白/低饱和像素，
 * 取权重最高那一段的加权均值，最后把 S/V 规整到暗背景上好看的范围。
 * 全图都没有可用颜色（纯黑白封面）时返回 0 —— 由调用方回落到默认蔚蓝。
 *
 * 纯函数、不碰 LVGL、不开辟内存，可在工作线程调用。
 */
uint32_t music_theme_rgb_from_cover(const uint16_t *px, int w, int h);

/* 当前主题色（0xRRGGBB）：没有封面时是 MUSIC_THEME_DEFAULT_RGB */
uint32_t music_theme_accent_rgb(void);

/* 次要控件的底色（主题色混进面板灰）：控制排里除播放键以外的圆按钮用它 */
uint32_t music_theme_dim_rgb(void);

#ifdef __cplusplus
}
#endif
