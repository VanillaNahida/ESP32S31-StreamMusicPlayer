/*
 * app_camera.cc —— 相机 App 页面
 *
 * 需求（2026-12 用户）：
 *   "添加应用相机，图标 assets/Camera.png，用来调用摄像头拍照并保存到 SD 卡的
 *    camera 文件夹，未插入 SD 卡的情况下只能预览不能拍照。保存格式为 JPG@640*480。"
 *
 * 线程纪律：
 *   - 预览转换、V4L2、JPEG 编码、写卡全部在 camera_service 的工作任务里；
 *   - 本文件只在 LVGL 任务里读服务状态、贴图、弹 Toast，**不做任何阻塞 IO**；
 *   - 页面销毁时先删 timer，再 camera_service_stop()（它会等任务退出）。
 *
 * 没插卡时：快门变灰，但仍可点击 —— 点了弹"未插入 SD 卡，只能预览"
 */
#include "app_camera.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "camera_service.h"
#include "storage_service.h"
#include "ui_app_registry.h"
#include "ui_core.h"
#include "ui_icons.h"
#include "ui_metrics.h"

static const char *TAG = "camera_app";

#define CAM_POLL_MS      33
#define CAM_TOPBAR_H     UI_BACK_BTN_SIZE
#define CAM_BOTTOM_H     UI_PX_H(96)
#define CAM_SHUTTER      UI_PX_H(76)

/* 保存目录：需求指定的 SD 卡 camera 文件夹 */
#define CAM_SAVE_DIR     "/sdcard/camera"

static lv_obj_t   *s_scr;
static lv_obj_t   *s_img;
static lv_obj_t   *s_flash;
static lv_obj_t   *s_hint_box;
static lv_obj_t   *s_hint;
static lv_obj_t   *s_pill;
static lv_obj_t   *s_pill_label;
static lv_obj_t   *s_shutter;
static lv_obj_t   *s_dot;
static lv_obj_t   *s_saving;
static lv_obj_t   *s_chip_v;
static lv_obj_t   *s_chip_h;
static lv_obj_t   *s_chip_v_label;
static lv_obj_t   *s_chip_h_label;
static bool        s_vflip_ui;
static bool        s_hmirror_ui;
static lv_timer_t *s_timer;

static lv_image_dsc_t s_dsc[2];
static bool           s_dsc_ready;
static uint32_t       s_drawn_seq;
static int            s_drawn_front = -1;

static camera_service_state_t s_ui_state;
static sd_state_t             s_ui_sd;
static bool                   s_ui_busy;

static char s_hint_cache[160];
static char s_pill_cache[64];

/* ------------------------------------------------------------------ 小工具 */

static void label_set_once(lv_obj_t *label, const char *text, char *cache, size_t cache_len)
{
    if (!label || !text) {
        return;
    }
    if (strcmp(cache, text) == 0) {
        return;
    }
    snprintf(cache, cache_len, "%s", text);
    lv_label_set_text(label, cache);
}

static const char *sd_text(void)
{
    switch (s_ui_sd) {
    case SD_STATE_READY:
        return "SD 卡就绪";
    case SD_STATE_ERROR:
        return "SD 卡异常 · 仅预览";
    default:
        return "未插 SD 卡 · 仅预览";
    }
}

/* ------------------------------------------------------------------ 方向开关 */

/*
 * 两个小药丸：上下 = sensor VFLIP，镜像 = sensor HFLIP。
 *
 * 本板摄像头模组是旋转 180° 安装的，所以默认两个都开（两次翻转 = 180°），
 * 预览和 JPG 才都是正的、不镜像。运行中切换只改标志，camera_service 会在
 * 下一帧到来前把寄存器写下去，预览与随后拍的照片一起变。
 */
static void chip_refresh(lv_obj_t *chip, lv_obj_t *label, bool on)
{
    if (!chip || !label) {
        return;
    }
    lv_obj_set_style_bg_color(chip, on ? UI_COLOR_ACCENT : UI_COLOR_PILL, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(chip, on ? LV_OPA_COVER : LV_OPA_80, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, on ? UI_COLOR_BG : UI_COLOR_FG_DIM, LV_PART_MAIN);
}

static lv_obj_t *make_chip(lv_obj_t *parent, const char *text, lv_event_cb_t cb, lv_obj_t **label_out)
{
    lv_obj_t *chip = lv_button_create(parent);
    lv_obj_remove_style_all(chip);
    lv_obj_set_size(chip, LV_SIZE_CONTENT, UI_PX_H(30));
    lv_obj_set_style_radius(chip, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(chip, UI_PX_W(10), LV_PART_MAIN);
    lv_obj_set_style_bg_color(chip, UI_COLOR_PILL, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(chip, LV_OPA_80, LV_PART_MAIN);
    lv_obj_add_event_cb(chip, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_remove_flag(chip, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *label = lv_label_create(chip);
    lv_obj_set_style_text_font(label, UI_FONT_SMALL, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, UI_COLOR_FG_DIM, LV_PART_MAIN);
    lv_label_set_text(label, text);
    lv_obj_center(label);

    if (label_out) {
        *label_out = label;
    }
    return chip;
}

static void on_vflip_chip(lv_event_t *e)
{
    (void)e;
    s_vflip_ui = !s_vflip_ui;
    camera_service_set_vflip(s_vflip_ui);
    chip_refresh(s_chip_v, s_chip_v_label, s_vflip_ui);
}

static void on_hmirror_chip(lv_event_t *e)
{
    (void)e;
    s_hmirror_ui = !s_hmirror_ui;
    camera_service_set_hmirror(s_hmirror_ui);
    chip_refresh(s_chip_h, s_chip_h_label, s_hmirror_ui);
}

/* ------------------------------------------------------------------ 快门外观 */

static void shutter_apply(bool enabled)
{
    lv_color_t c = enabled ? lv_color_white() : lv_color_hex(0x74747E);
    lv_obj_set_style_border_color(s_shutter, c, LV_PART_MAIN);
    lv_obj_set_style_border_opa(s_shutter, enabled ? LV_OPA_COVER : LV_OPA_60, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_dot, c, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_dot, enabled ? LV_OPA_COVER : LV_OPA_50, LV_PART_MAIN);
}

static bool can_shoot(void)
{
    return s_ui_state == CAMERA_SERVICE_STREAMING &&
           s_ui_sd == SD_STATE_READY &&
           !s_ui_busy;
}

/* ------------------------------------------------------------------ 闪白 */

static void flash_exec(void *var, int32_t v)
{
    lv_obj_set_style_bg_opa((lv_obj_t *)var, (lv_opa_t)v, LV_PART_MAIN);
}

static void flash_fire(void)
{
    if (!s_flash) {
        return;
    }
    lv_anim_delete(s_flash, NULL);
    lv_obj_set_style_bg_opa(s_flash, LV_OPA_60, LV_PART_MAIN);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_flash);
    lv_anim_set_values(&a, LV_OPA_60, 0);
    lv_anim_set_time(&a, 180);
    lv_anim_set_exec_cb(&a, flash_exec);
    lv_anim_start(&a);
}

/* ------------------------------------------------------------------ 状态刷新 */

static void refresh_pill(void)
{
    const char *txt = sd_text();
    label_set_once(s_pill_label, txt, s_pill_cache, sizeof(s_pill_cache));

    lv_color_t bg = UI_COLOR_PILL;
    if (s_ui_sd == SD_STATE_READY) {
        bg = lv_color_hex(0x1E6B4F);
    } else if (s_ui_sd == SD_STATE_ERROR) {
        bg = lv_color_hex(0x7A3B3B);
    }
    lv_obj_set_style_bg_color(s_pill, bg, LV_PART_MAIN);
}

static void refresh_hint(void)
{
    char buf[sizeof(s_hint_cache)];

    switch (s_ui_state) {
    case CAMERA_SERVICE_STARTING:
        snprintf(buf, sizeof(buf), "正在启动相机…");
        lv_obj_remove_flag(s_hint_box, LV_OBJ_FLAG_HIDDEN);
        break;
    case CAMERA_SERVICE_ERROR:
        snprintf(buf, sizeof(buf), "相机不可用\n%s", camera_service_error());
        lv_obj_remove_flag(s_hint_box, LV_OBJ_FLAG_HIDDEN);
        break;
    case CAMERA_SERVICE_STREAMING:
        if (s_drawn_front < 0) {
            snprintf(buf, sizeof(buf), "等待画面…");
            lv_obj_remove_flag(s_hint_box, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_hint_box, LV_OBJ_FLAG_HIDDEN);
            return;
        }
        break;
    default:
        snprintf(buf, sizeof(buf), "相机已停止");
        lv_obj_remove_flag(s_hint_box, LV_OBJ_FLAG_HIDDEN);
        break;
    }
    label_set_once(s_hint, buf, s_hint_cache, sizeof(s_hint_cache));
}

static void refresh_saving(void)
{
    if (!s_saving) {
        return;
    }
    if (s_ui_busy) {
        lv_obj_remove_flag(s_saving, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_saving, LV_OBJ_FLAG_HIDDEN);
    }
}

/* ------------------------------------------------------------------ 轮询 */

static void attach_preview(void)
{
    if (s_dsc_ready) {
        return;
    }
    const uint8_t *b0 = camera_service_buffer(0);
    const uint8_t *b1 = camera_service_buffer(1);
    if (!b0 || !b1) {
        return;
    }
    for (int i = 0; i < 2; i++) {
        memset(&s_dsc[i], 0, sizeof(s_dsc[i]));
        s_dsc[i].header.magic = LV_IMAGE_HEADER_MAGIC;
        s_dsc[i].header.cf = LV_COLOR_FORMAT_RGB565;
        s_dsc[i].header.w = CAMERA_SERVICE_WIDTH;
        s_dsc[i].header.h = CAMERA_SERVICE_HEIGHT;
        s_dsc[i].header.stride = CAMERA_SERVICE_WIDTH * 2;
        s_dsc[i].data_size = (uint32_t)CAMERA_SERVICE_WIDTH * CAMERA_SERVICE_HEIGHT * 2;
        s_dsc[i].data = (i == 0) ? b0 : b1;
    }
    s_dsc_ready = true;
}

static void on_shutter(lv_event_t *e)
{
    (void)e;

    if (s_ui_state != CAMERA_SERVICE_STREAMING) {
        ui_toast("相机还没准备好", 1500);
        return;
    }
    if (storage_service_sd_state() != SD_STATE_READY) {
        ui_toast("未插入 SD 卡，只能预览", 1800);
        return;
    }
    if (camera_service_snapshot_busy()) {
        ui_toast("正在保存上一张…", 1200);
        return;
    }
    if (!camera_service_snapshot_request(CAM_SAVE_DIR)) {
        ui_toast("拍照请求失败（相机未就绪）", 1600);
        return;
    }

    s_ui_busy = true;
    refresh_saving();
    shutter_apply(false);
    flash_fire();
}

static void poll_cb(lv_timer_t *t)
{
    (void)t;
    if (!s_scr) {
        return;
    }

    /* 相机状态 */
    camera_service_state_t st = camera_service_state();
    if (st != s_ui_state) {
        s_ui_state = st;
        refresh_hint();
        shutter_apply(can_shoot());
    }

    /* 预览帧 */
    if (st == CAMERA_SERVICE_STREAMING) {
        attach_preview();
        int front = camera_service_front();
        uint32_t seq = camera_service_seq();
        if (s_dsc_ready && front >= 0 && front <= 1 &&
            (front != s_drawn_front || seq != s_drawn_seq)) {
            lv_image_set_src(s_img, &s_dsc[front]);
            lv_obj_remove_flag(s_img, LV_OBJ_FLAG_HIDDEN);
            lv_obj_invalidate(s_img);
            s_drawn_front = front;
            s_drawn_seq = seq;
            if (s_ui_state == CAMERA_SERVICE_STREAMING) {
                refresh_hint();   /* 第一帧到了就把"等待画面"收掉 */
            }
        }
    }

    /* SD 三态（存储服务自己的热插拔任务在维护它） */
    sd_state_t sd = storage_service_sd_state();
    if (sd != s_ui_sd) {
        s_ui_sd = sd;
        refresh_pill();
        shutter_apply(can_shoot());
    }

    /* 拍照结果 */
    camera_snapshot_result_t res;
    if (camera_service_snapshot_poll(&res)) {
        if (res.ok) {
            const char *name = strrchr(res.path, '/');
            ui_toast(name ? name + 1 : res.path, 2200);
        } else {
            ui_toast(res.message[0] ? res.message : "保存失败", 2600);
        }
    }

    bool busy = camera_service_snapshot_busy();
    if (busy != s_ui_busy) {
        s_ui_busy = busy;
        refresh_saving();
        shutter_apply(can_shoot());
    }
}

/* ------------------------------------------------------------------ 页面 */

static void on_page_deleted(lv_event_t *e)
{
    (void)e;

    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    if (s_flash) {
        lv_anim_delete(s_flash, NULL);
    }
    s_scr = NULL;

    /* 先停服务（会等采集任务退出、关闭 /dev/video、释放预览缓冲），
     * 再清对象指针；screen 本身由 router 删除。 */
    camera_service_stop();

    s_img = NULL;
    s_flash = NULL;
    s_hint_box = NULL;
    s_hint = NULL;
    s_pill = NULL;
    s_pill_label = NULL;
    s_shutter = NULL;
    s_dot = NULL;
    s_saving = NULL;
    s_chip_v = NULL;
    s_chip_h = NULL;
    s_chip_v_label = NULL;
    s_chip_h_label = NULL;

    s_dsc_ready = false;
    s_drawn_seq = 0;
    s_drawn_front = -1;
    s_ui_busy = false;
    s_ui_sd = SD_STATE_ABSENT;
    s_hint_cache[0] = '\0';
    s_pill_cache[0] = '\0';
}

lv_obj_t *camera_page_build(void)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    ui_screen_apply_default_bg(scr);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(scr, 0, LV_PART_MAIN);

    s_ui_state = CAMERA_SERVICE_IDLE;
    s_ui_sd = storage_service_sd_state();
    s_vflip_ui = camera_service_vflip();
    s_hmirror_ui = camera_service_hmirror();
    s_ui_busy = false;
    s_drawn_seq = 0;
    s_drawn_front = -1;
    s_hint_cache[0] = '\0';
    s_pill_cache[0] = '\0';

    /* 预览：1:1 居中（不缩放，避免每帧重采样） */
    s_img = lv_image_create(scr);
    lv_obj_set_size(s_img, CAMERA_SERVICE_WIDTH, CAMERA_SERVICE_HEIGHT);
    lv_obj_set_pos(s_img, (UI_W - CAMERA_SERVICE_WIDTH) / 2, (UI_H - CAMERA_SERVICE_HEIGHT) / 2);
    lv_obj_add_flag(s_img, LV_OBJ_FLAG_HIDDEN);

    /* 闪白层（在控制条下面，只盖预览） */
    s_flash = lv_obj_create(scr);
    lv_obj_remove_style_all(s_flash);
    lv_obj_set_size(s_flash, UI_W, UI_H);
    lv_obj_set_pos(s_flash, 0, 0);
    lv_obj_set_style_bg_color(s_flash, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_flash, 0, LV_PART_MAIN);
    lv_obj_remove_flag(s_flash, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_flash, LV_OBJ_FLAG_SCROLLABLE);

    /* 顶栏：标题 + 方向开关 + SD 状态（状态栏仍在最上面，不遮） */
    lv_obj_t *top = lv_obj_create(scr);
    lv_obj_remove_style_all(top);
    lv_obj_set_pos(top, 0, UI_STATUSBAR_H);
    lv_obj_set_size(top, UI_W, CAM_TOPBAR_H);
    lv_obj_set_style_bg_color(top, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(top, LV_OPA_40, LV_PART_MAIN);
    lv_obj_set_style_pad_left(top, UI_HEADER_TEXT_X, LV_PART_MAIN);
    lv_obj_set_style_pad_right(top, UI_PAGE_PAD * 2, LV_PART_MAIN);
    lv_obj_set_style_pad_column(top, UI_PX_W(12), LV_PART_MAIN);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(top);
    lv_obj_set_style_text_font(title, UI_FONT_TITLE_22, LV_PART_MAIN);
    lv_obj_set_style_text_color(title, UI_COLOR_FG, LV_PART_MAIN);
    lv_label_set_text(title, "相机");

    /* 右侧一组：SD 药丸 + 上下翻转 + 镜像（镜像在最右上角） */
    lv_obj_t *right = lv_obj_create(top);
    lv_obj_remove_style_all(right);
    lv_obj_set_size(right, LV_SIZE_CONTENT, UI_PX_H(30));
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(right, UI_PX_W(8), LV_PART_MAIN);
    lv_obj_remove_flag(right, LV_OBJ_FLAG_SCROLLABLE);

    s_pill = lv_obj_create(right);
    lv_obj_remove_style_all(s_pill);
    lv_obj_set_size(s_pill, LV_SIZE_CONTENT, UI_PX_H(30));
    lv_obj_set_style_radius(s_pill, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_pill, UI_COLOR_PILL, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_pill, LV_OPA_80, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_pill, UI_PX_W(12), LV_PART_MAIN);
    lv_obj_remove_flag(s_pill, LV_OBJ_FLAG_SCROLLABLE);

    s_pill_label = lv_label_create(s_pill);
    lv_obj_set_style_text_font(s_pill_label, UI_FONT_SMALL, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_pill_label, UI_COLOR_FG, LV_PART_MAIN);
    lv_label_set_text(s_pill_label, sd_text());
    lv_obj_center(s_pill_label);

    s_chip_v = make_chip(right, "上下", on_vflip_chip, &s_chip_v_label);
    s_chip_h = make_chip(right, "镜像", on_hmirror_chip, &s_chip_h_label);
    chip_refresh(s_chip_v, s_chip_v_label, s_vflip_ui);
    chip_refresh(s_chip_h, s_chip_h_label, s_hmirror_ui);

    /* 底栏：左右是小字说明，快门是独立放在屏幕上的圆环 */
    lv_obj_t *bot = lv_obj_create(scr);
    lv_obj_remove_style_all(bot);
    lv_obj_set_pos(bot, 0, UI_H - CAM_BOTTOM_H);
    lv_obj_set_size(bot, UI_W, CAM_BOTTOM_H);
    lv_obj_set_style_bg_color(bot, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bot, LV_OPA_50, LV_PART_MAIN);
    lv_obj_remove_flag(bot, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *res = lv_label_create(bot);
    lv_obj_set_style_text_font(res, UI_FONT_SMALL, LV_PART_MAIN);
    lv_obj_set_style_text_color(res, UI_COLOR_FG_DIM, LV_PART_MAIN);
    lv_label_set_text(res, "640x480");
    lv_obj_align(res, LV_ALIGN_LEFT_MID, UI_PX_W(20), 0);

    lv_obj_t *fmt = lv_label_create(bot);
    lv_obj_set_style_text_font(fmt, UI_FONT_SMALL, LV_PART_MAIN);
    lv_obj_set_style_text_color(fmt, UI_COLOR_FG_DIM, LV_PART_MAIN);
    lv_label_set_text(fmt, "JPG");
    lv_obj_align(fmt, LV_ALIGN_RIGHT_MID, -UI_PX_W(20), 0);

    s_shutter = lv_button_create(scr);
    lv_obj_remove_style_all(s_shutter);
    lv_obj_set_size(s_shutter, CAM_SHUTTER, CAM_SHUTTER);
    lv_obj_set_style_radius(s_shutter, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_shutter, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_shutter, UI_PX_H(5), LV_PART_MAIN);
    lv_obj_set_style_border_color(s_shutter, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_opa(s_shutter, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_align(s_shutter, LV_ALIGN_BOTTOM_MID, 0, -UI_PX_H(10));
    lv_obj_add_event_cb(s_shutter, on_shutter, LV_EVENT_CLICKED, NULL);

    s_dot = lv_obj_create(s_shutter);
    lv_obj_remove_style_all(s_dot);
    lv_obj_set_size(s_dot, UI_PX_H(28), UI_PX_H(28));
    lv_obj_set_style_radius(s_dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_dot, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_dot, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_center(s_dot);
    lv_obj_remove_flag(s_dot, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_dot, LV_OBJ_FLAG_SCROLLABLE);

    /* 保存中提示（快门上方） */
    s_saving = lv_label_create(scr);
    lv_obj_set_style_text_font(s_saving, UI_FONT_SMALL, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_saving, UI_COLOR_FG, LV_PART_MAIN);
    lv_label_set_text(s_saving, "保存中…");
    lv_obj_align(s_saving, LV_ALIGN_BOTTOM_MID, 0, -(CAM_BOTTOM_H + UI_PX_H(4)));
    lv_obj_add_flag(s_saving, LV_OBJ_FLAG_HIDDEN);

    /* 居中状态/错误提示 */
    s_hint_box = lv_obj_create(scr);
    lv_obj_remove_style_all(s_hint_box);
    lv_obj_set_size(s_hint_box, UI_PCT_X(70), LV_SIZE_CONTENT);
    lv_obj_set_style_radius(s_hint_box, UI_PX_H(12), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_hint_box, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_hint_box, LV_OPA_60, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_hint_box, UI_PX_H(16), LV_PART_MAIN);
    lv_obj_align(s_hint_box, LV_ALIGN_CENTER, 0, 0);
    lv_obj_remove_flag(s_hint_box, LV_OBJ_FLAG_SCROLLABLE);

    s_hint = lv_label_create(s_hint_box);
    lv_obj_set_width(s_hint, LV_PCT(100));
    lv_obj_set_style_text_font(s_hint, UI_FONT_TEXT, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_hint, UI_COLOR_FG, LV_PART_MAIN);
    lv_obj_set_style_text_align(s_hint, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_label_set_text(s_hint, "正在启动相机…");
    lv_obj_center(s_hint);

    s_scr = scr;
    s_dsc_ready = false;
    attach_preview();

    if (camera_service_start() != ESP_OK) {
        ESP_LOGW(TAG, "camera_service_start failed: %s", camera_service_error());
    }
    attach_preview();   /* start 成功后缓冲才存在 */
    s_ui_state = camera_service_state();

    s_timer = lv_timer_create(poll_cb, CAM_POLL_MS, NULL);

    lv_obj_add_event_cb(scr, on_page_deleted, LV_EVENT_DELETE, NULL);

    refresh_pill();
    refresh_hint();
    shutter_apply(false);

    return scr;
}

/* ------------------------------------------------------------------ 注册 */

void app_camera_register(void)
{
    static const app_desc_t cam = {
        "camera", "相机", LV_SYMBOL_IMAGE, 0x56D4FE,
        camera_page_build, NULL, NULL, 36, 0,
        &camera_logo,
    };
    ui_app_register(&cam);
}