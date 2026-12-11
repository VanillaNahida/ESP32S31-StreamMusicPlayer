/*
 * ao_avatar.cc —— 账号页头像：工作线程抓取/解码 + LVGL 任务建 dsc
 *
 * 线程与产权（照 ao_pl_cover.cc 的规矩）：
 *   - 只有工作线程写 s_out_*，发布顺序：像素/宽高/代次 → ready → busy=false；
 *   - 只有 LVGL 任务释放 s_px / s_dsc（贴图前提：lv_image 已不再引用）；
 *   - 请求里的 URL 是**拷贝**，工作线程不读页面/模型的内存；
 *   - **同一时刻只允许一个抓取任务**：抓取中又 want 了新 URL，只记下
 *     s_want_url（最新目标）；旧结果回来时代次/URL 对不上就丢弃，再起新任务。
 *     这样绝不会出现两个任务同时写 s_out_*。
 */
#include "ao_avatar.h"

#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "media_meta.h"

#include "ao_common.h"

/* HTTP(TLS) + JPEG 软解都在这个任务里：与 ao_pl_cover 同一档 12 KB */
#define AVATAR_STACK  (12 * 1024)

typedef struct {
    char     url[ONLINE_URL_MAX];
    uint32_t gen;
} avatar_req_t;

static const char *TAG = AO_TAG;

/* ---- 当前贴着的这一张 ---- */
static char             s_cur_url[ONLINE_URL_MAX];
static uint8_t         *s_px;
static lv_image_dsc_t  *s_dsc;

/* ---- 目标与在途请求 ---- */
static char             s_want_url[ONLINE_URL_MAX];   /* 最新想要的 URL */
static char             s_req_url[ONLINE_URL_MAX];    /* 在途请求的 URL */
static volatile bool    s_busy;
static uint32_t         s_gen = 1;                    /* 每次起任务 +1；release +1 作废 */

/* ---- 工作线程的产出槽位 ---- */
static volatile bool     s_ready;
static uint8_t          *s_out_px;
static int               s_out_w;
static int               s_out_h;
static volatile uint32_t s_out_gen;

static void avatar_cache_drop(void)
{
    if (s_dsc) {
        free(s_dsc);
        s_dsc = NULL;
    }
    if (s_px) {
        media_meta_cover_free(s_px);
        s_px = NULL;
    }
}

static void avatar_task(void *arg)
{
    avatar_req_t *req = (avatar_req_t *)arg;
    char url[ONLINE_URL_MAX];
    snprintf(url, sizeof(url), "%s", req->url);
    const uint32_t gen = req->gen;
    free(req);

    uint8_t *img = NULL;
    size_t   len = 0;
    uint8_t *px  = NULL;
    int      w = 0, h = 0;

    esp_err_t err = online_netease_avatar_data(url, &img, &len);
    if (err == ESP_OK && img && len) {
        err = media_meta_image_mem_rgb565(img, len, AO_AVATAR_SIDE, &px, &w, &h);
    }
    if (img) {
        free(img);          /* online_service 给的拷贝，用完就还 */
    }
    if (err != ESP_OK) {
        ESP_LOGD(TAG, "avatar unavailable (%s)", esp_err_to_name(err));
        px = NULL;
    }

    s_out_px  = px;
    s_out_w   = w;
    s_out_h   = h;
    s_out_gen = gen;
    s_ready   = true;       /* 发布顺序不可改，见文件头 */
    s_busy    = false;
    vTaskDelete(NULL);
}

/* 起一个抓取任务（只在 s_busy=false 时调；单任务纪律见文件头） */
static void avatar_start(void)
{
    /* s_ready：工作线程刚发布、轮询还没搬走 —— 这时绝不能起新任务，
     * 否则新任务会覆盖 s_out_px，上一张像素就泄漏了。 */
    if (s_busy || s_ready || !s_want_url[0]) {
        return;
    }
    if (strcmp(s_cur_url, s_want_url) == 0) {
        return;             /* 屏上已经是这张 */
    }

    avatar_req_t *req = (avatar_req_t *)malloc(sizeof(*req));
    if (!req) {
        return;
    }
    snprintf(req->url, sizeof(req->url), "%s", s_want_url);
    req->gen = ++s_gen;
    snprintf(s_req_url, sizeof(s_req_url), "%s", s_want_url);

    s_busy = true;
    if (xTaskCreate(avatar_task, "ao_avatar", AVATAR_STACK, req, 2, NULL) != pdPASS) {
        s_busy = false;
        free(req);
        ESP_LOGW(TAG, "avatar task create failed");
    }
}

void ao_avatar_want(const char *url)
{
    if (!url) {
        url = "";
    }
    if (!url[0]) {
        ao_avatar_release();
        return;
    }
    snprintf(s_want_url, sizeof(s_want_url), "%s", url);
    avatar_start();
}

const lv_image_dsc_t *ao_avatar_dsc(void)
{
    return s_dsc;
}

bool ao_avatar_tick(void)
{
    bool installed = false;
    bool want_changed = false;

    if (s_ready) {
        s_ready = false;
        uint8_t *px = s_out_px;
        const int w = s_out_w;
        const int h = s_out_h;
        const uint32_t gen = s_out_gen;
        s_out_px = NULL;
        s_out_gen = 0;

        want_changed = (strcmp(s_req_url, s_want_url) != 0);
        const bool fresh = px && w > 0 && h > 0 && gen == s_gen && !want_changed;
        if (!fresh) {
            if (px) {
                media_meta_cover_free(px);   /* 旧目标/旧账号：作废 */
            }
        } else {
            avatar_cache_drop();
            lv_image_dsc_t *dsc = (lv_image_dsc_t *)calloc(1, sizeof(*dsc));
            if (!dsc) {
                media_meta_cover_free(px);
            } else {
                dsc->header.magic  = LV_IMAGE_HEADER_MAGIC;
                dsc->header.cf     = LV_COLOR_FORMAT_RGB565;
                dsc->header.w      = (uint32_t)w;
                dsc->header.h      = (uint32_t)h;
                dsc->header.stride = (uint32_t)w * 2u;
                dsc->data_size     = (uint32_t)w * 2u * (uint32_t)h;
                dsc->data          = px;

                s_px  = px;
                s_dsc = dsc;
                snprintf(s_cur_url, sizeof(s_cur_url), "%s", s_req_url);
                ESP_LOGI(TAG, "avatar %dx%d ready", w, h);
                installed = true;
            }
        }
    }

    /*
     * 抓取期间目标变了（用户换账号/服务端换了 avatarUrl）：旧结果已丢弃，
     * 这里补起新任务。**失败不自动重试** —— 下一次页面重建会再 want 一次，
     * 避免服务端不可用时每 200 ms 打一发。
     */
    if (!s_busy && want_changed && s_want_url[0] &&
        strcmp(s_cur_url, s_want_url) != 0) {
        avatar_start();
    }
    return installed;
}

void ao_avatar_release(void)
{
    s_gen++;                /* 作废在途请求 */
    s_want_url[0] = 0;
    s_cur_url[0]  = 0;
    if (s_ready) {
        s_ready = false;
        if (s_out_px) {
            media_meta_cover_free(s_out_px);
            s_out_px = NULL;
        }
        s_out_gen = 0;
    }
    avatar_cache_drop();
}
