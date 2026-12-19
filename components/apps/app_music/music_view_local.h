/* 本地音乐列表页（视图层） */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 建整页（路由 page_desc_t.create 用）：page_local */
lv_obj_t *music_view_local_build(void);

#ifdef __cplusplus
}
#endif
