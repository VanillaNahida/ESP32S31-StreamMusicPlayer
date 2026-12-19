/* 相机 App（640x480 预览 + JPG 拍照到 SD 卡） */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 注册到桌面（只登记描述符；页面在用户点击时才建） */
void app_camera_register(void);

/* 页面构建入口（app_desc_t.create 用） */
lv_obj_t *camera_page_build(void);

#ifdef __cplusplus
}
#endif