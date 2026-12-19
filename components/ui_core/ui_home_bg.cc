/* 首页背景图由构建系统嵌入。 */
#include "ui_home_bg.h"

#include <stdlib.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_lv_adapter.h"
#include "ui_metrics.h"
#include "media_meta.h"

static const char *TAG = "ui_home_bg";

/* 构建时嵌进来的 JPEG（ui_core/CMakeLists.txt 的 target_add_binary_data ... RENAME_TO） */
extern "C" const uint8_t _binary_home_bg_jpg_start[];
extern "C" const uint8_t _binary_home_bg_jpg_end[];

/*
 * 壁纸压暗程度：0 = 原图（亮色天空，浅色文字看不清），255 = 全黑。
 * ≈47% 是我按"壁纸还看得出、时钟和图标名读得清"取的中间值；嫌暗/嫌亮改这一个数。
 * 这个值现在只在解码后一次性使用，不再参与每帧绘制。
 */
#define HOME_BG_DIM_OPA     120
#define HOME_BG_TASK_STACK  (8 * 1024)   /* 与 app_music 的封面解码任务同量级 */
#define HOME_BG_LOCK_MS     2000         /* 等 LVGL 锁的上限（等不到就放弃这次贴图） */

/* 把压暗一次性烘进 RGB565 像素（等价于按 opa 叠一层黑）。只在解码任务里跑一次。 */
static void dim_rgb565_in_place(uint8_t *px, int w, int h, int opa)
{
    if (!px || w <= 0 || h <= 0 || opa <= 0) {
        return;
    }
    if (opa > 255) {
        opa = 255;
    }
    const uint32_t keep = 255u - (uint32_t)opa;
    uint16_t *p = (uint16_t *)px;
    const size_t n = (size_t)w * (size_t)h;
    for (size_t i = 0; i < n; i++) {
        const uint16_t v = p[i];
        uint32_t r = (v >> 11) & 0x1F;
        uint32_t g = (v >> 5) & 0x3F;
        uint32_t b = v & 0x1F;
        r = (r * keep + 127u) / 255u;
        g = (g * keep + 127u) / 255u;
        b = (b * keep + 127u) / 255u;
        p[i] = (uint16_t)((r << 11) | (g << 5) | b);
    }
}

static uint8_t        *s_px;
static int             s_px_w;
static int             s_px_h;
static lv_image_dsc_t *s_dsc;
static bool            s_started;
static lv_obj_t       *s_scr;        /* 当前首页 screen（NULL = 首页不在） */

/* 把已经解好的图贴到首页（没有图或没有首页就什么都不做）。LVGL 任务/持锁上下文。 */
static void home_bg_apply(void)
{
    if (!s_scr || !s_dsc) {
        return;
    }
    lv_obj_set_style_bg_image_src(s_scr, s_dsc, LV_PART_MAIN);
    lv_obj_set_style_bg_image_opa(s_scr, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_image_tiled(s_scr, false, LV_PART_MAIN);   /* 原尺寸居中 = 满屏 */
    /* 压暗已经烘进像素（见 dim_rgb565_in_place），这里不再设 recolor。 */
}

static void home_bg_task(void *arg)
{
    (void)arg;
    const size_t len = (size_t)(_binary_home_bg_jpg_end - _binary_home_bg_jpg_start);
    uint8_t *px = NULL;
    int w = 0;
    int h = 0;

    /* max_dim 传 UI_W：图正好 800x480，解码器在 long_side <= max_dim 时不缩放 */
    esp_err_t err = media_meta_image_mem_rgb565(_binary_home_bg_jpg_start, len, UI_W,
                                                &px, &w, &h);
    if (err != ESP_OK || !px || w <= 0 || h <= 0) {
        ESP_LOGW(TAG, "background.jpg decode failed: %s —— 首页用纯色背景",
                 esp_err_to_name(err));
        vTaskDeleteWithCaps(NULL);
        return;
    }

    /* 一次性压暗：之后每帧只做普通 RGB565 贴图，不再走 LVGL 的 recolor_only()。 */
    dim_rgb565_in_place(px, w, h, HOME_BG_DIM_OPA);

    s_px   = px;
    s_px_w = w;
    s_px_h = h;
    s_dsc  = (lv_image_dsc_t *)calloc(1, sizeof(lv_image_dsc_t));
    if (!s_dsc) {
        ESP_LOGW(TAG, "background dsc alloc failed —— 首页用纯色背景");
        media_meta_cover_free(px);
        s_px = NULL;
        vTaskDeleteWithCaps(NULL);
        return;
    }
    s_dsc->header.magic  = LV_IMAGE_HEADER_MAGIC;
    s_dsc->header.cf     = LV_COLOR_FORMAT_RGB565;
    s_dsc->header.w      = (uint32_t)w;
    s_dsc->header.h      = (uint32_t)h;
    s_dsc->header.stride = (uint32_t)w * 2u;
    s_dsc->data_size     = (uint32_t)w * 2u * (uint32_t)h;
    s_dsc->data          = s_px;
    ESP_LOGI(TAG, "home background decoded %dx%d", w, h);

    /*
     * 贴图这一步是 LVGL 操作，而本任务不是 LVGL 任务 —— 按 AGENTS §6 走适配器锁
     * （首页此刻多半已经建好；没建好就等 ui_home_bg_bind() 那边贴）。
     */
    if (esp_lv_adapter_lock(HOME_BG_LOCK_MS) == ESP_OK) {
        home_bg_apply();
        esp_lv_adapter_unlock();
    } else {
        ESP_LOGW(TAG, "LVGL lock timeout —— 背景图等首页重建时再贴");
    }
    vTaskDeleteWithCaps(NULL);
}

void ui_home_bg_start(void)
{
    if (s_started) {
        return;
    }
    s_started = true;
    /* 优先级 2：比启动图解码（3）低一点 —— 用户先看到的是启动图 */
    if (xTaskCreatePinnedToCoreWithCaps(home_bg_task, "home_bg", HOME_BG_TASK_STACK, NULL, 2,
                                        NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGW(TAG, "home_bg task create failed —— 首页用纯色背景");
    }
}

void ui_home_bg_bind(lv_obj_t *home_scr)
{
    s_scr = home_scr;
    /* 图还没解好 / 解码失败 / 首页已销毁 —— home_bg_apply() 自己会判空跳过；
     * 解好那一刻若首页已经在，解码任务会自己贴上来（见 home_bg_task）。 */
    home_bg_apply();
}