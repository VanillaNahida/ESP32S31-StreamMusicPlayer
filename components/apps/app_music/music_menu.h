/* 播放器页的"设置"弹窗 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 打开（已经开着就直接返回，不重复弹） */
void music_menu_open(void);
/* 页面销毁时收尾：浮层挂在 lv_layer_top() 上，不会随页面自动消失，必须显式关 */
void music_menu_on_page_delete(void);

#ifdef __cplusplus
}
#endif
