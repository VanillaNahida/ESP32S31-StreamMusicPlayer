/* 输出设备：控制排上的按钮 + 选择弹窗 + 音量键 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 控制排上的音量键：从右边缘滑出竖向音量条（ui_volume_panel.cc） */
void music_view_output_on_volume(lv_event_t *e);

/*
 * 造控制排上的输出设备按钮：点 = 打开选择弹窗，长按 = 直接跳到"设置 → 蓝牙"。
 * 返回按钮对象（图标 label 由本模块自己记住）。
 *
 * 短按必须挂 LV_EVENT_SHORT_CLICKED 而不是 CLICKED：
 *   indev_proc_release() 里 SHORT_CLICKED 只在 long_pr_sent == 0 时才发，
 *   而 CLICKED 是无条件发的 —— 用 CLICKED 的话长按之后松手会
 *   "既跳了设置页、又开出选择弹窗"（同源结论见 AGENTS 14.6）。
 */
lv_obj_t *music_view_output_make_btn(lv_obj_t *parent);

/* 按钮图标跟着实际输出走（由 tick 调用，改动才写 LVGL） */
void music_view_output_sync(void);

/* 页面销毁：显式关掉挂在 top layer 上的弹窗并清掉按钮指针 */
void music_view_output_on_page_delete(void);

#ifdef __cplusplus
}
#endif
