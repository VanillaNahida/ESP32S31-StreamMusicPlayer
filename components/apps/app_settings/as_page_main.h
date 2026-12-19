/* 设置一级页（主页）的构建入口 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 构建设置主页（一级页）。注册表里的 create 回调。 */
lv_obj_t *page_settings(void);

#ifdef __cplusplus
}
#endif
