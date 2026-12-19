/* 频谱采样与显示分离，界面更新由 LVGL 任务执行。 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * app 启动时调一次：读 NVS 里的开关 + 注册 PCM 监视回调（与页面是否打开无关）。
 * 这里不分配任何内存 —— 它跑在射频初始化之前，内部 RAM 要留给 Wi-Fi/蓝牙
 *   协议栈与 TLS 的 AES DMA（2026-11 真机踩过：频谱先吃掉 36 KB 内部 RAM，
 *   随后 esp-aes 申请不到 DMA 缓冲，HTTPS 写请求失败、账号歌单拉取失败）。
 */
void music_spectrum_init(void);

/* 建控件：在播放器页右侧列里、进度条之前调（列顺序 = 视觉顺序）。
 * 内存（环形缓冲 + FFT/窗/dsp 表）在这里才懒分配，环形缓冲优先 PSRAM。 */
void music_spectrum_attach(lv_obj_t *parent);
/* 页面销毁时调：删定时器、清指针，并把 FFT/窗占的内部 RAM 还给系统
 * （子控件随父对象一起销毁，不要手动删） */
void music_spectrum_detach(void);

bool music_spectrum_enabled(void);
/* 开/关：立即生效（隐藏/显示 + 暂停/恢复定时器）+ 落 NVS */
void music_spectrum_set_enabled(bool on);

/* 主题色变化时调（music_view_player_accent_apply）：柱子的底色跟着封面走 */
void music_spectrum_set_accent(uint32_t rgb);

#ifdef __cplusplus
}
#endif
