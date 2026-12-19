/* 账号页头像：按 URL 异步下载 + 解码成 84px RGB565 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

#include "online_service.h"
#include "ui_metrics.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 设计稿头像直径 84（屏幕 480 高）—— 解码就按这个尺寸，运行期不缩放 */
#define AO_AVATAR_SIDE  UI_PX_H(84)

/*
 * 请求显示某个头像 URL。
 *   - 与当前已加载/正在加载的 URL 相同 → 什么都不做；
 *   - URL 为空 → 释放当前头像，页面显示占位头像。
 * 只应在 LVGL 任务调用。
 */
void ao_avatar_want(const char *url);

/* 当前可用的头像描述符（没解好/已释放 = NULL） */
const lv_image_dsc_t *ao_avatar_dsc(void);

/* 200 ms 轮询里调：取工作线程结果 → 建 dsc。返回 true = 有一张新图可上屏
 * （调用方据此重建账号页；页面重建是 LVGL 任务里安全的）。 */
bool ao_avatar_tick(void);

/* 释放当前头像（换账号/退出/页面销毁；调用前确保 lv_image 已不再引用 dsc） */
void ao_avatar_release(void);

#ifdef __cplusplus
}
#endif
