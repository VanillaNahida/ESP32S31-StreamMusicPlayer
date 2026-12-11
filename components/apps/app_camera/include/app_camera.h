/*
 * app_camera.h —— 相机 App（640x480 预览 + JPG 拍照到 SD 卡）
 *
 * 注册方式（main.cc，与 app_gallery_register 同一步）：
 *     app_camera_register();
 *
 * 页面行为：
 *   - 全屏预览 640x480（左右黑边），顶部标题 + 上下/镜像开关 + SD 状态，底部快门；
 *   - 插着可用 SD 卡时快门可用，照片存到 /sdcard/camera/IMG_xxxx.jpg；
 *   - 没插卡（或卡异常）时只预览，点快门只弹提示，不写任何文件；
 *   - 右上角「上下 / 镜像」直接改 sensor 的 VFLIP/HFLIP，预览和照片同时生效
 *     （本板模组旋转 180° 安装，默认两个都开）；
 *
 * 依赖：camera_service（采集/编码/落盘）、storage_service（SD 三态）、ui_core。
 */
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