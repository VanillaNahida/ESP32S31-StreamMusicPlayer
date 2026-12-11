/*
 * camera_service.cc —— 板载 DVP 摄像头：640x480 预览 + JPG 拍照
 *
 * 采集链路（全部在工作任务里，core 0）：
 *   board manager "camera" 设备（esp_video / DVP）
 *     → VIDIOC_ENUM_SENSOR_FMT 找 640x480 YUV422（OV3660=YUYV，SC101IOT=UYVY）
 *     → VIDIOC_S_SENSOR_FMT 切 sensor 档位
 *     → VIDIOC_S_FMT / REQBUFS / mmap / STREAMON
 *     → DQBUF → YUV422→RGB565（预览双缓冲）→ QBUF
 *     → 有拍照请求时：同一帧 → esp_new_jpeg → /sdcard/camera/IMG_xxxx.jpg
 *
 * 关键取舍：
 *   - 不在 LVGL 任务里做任何 V4L2/JPEG/文件 IO，否则预览一卡就是整屏卡住；
 *   - 用 sensor 的 YUV422 档而不是 OV3660 的硬件 JPEG 档：本板可能装
 *     SC101IOT（只有 YUV），统一软件编码才能两种模组都出 640x480 JPG；
 *   - DQBUF 设 200 ms 超时，stop 时最多等一个超时周期就能退出，不会把
 *     LVGL 任务永久卡在 ioctl 上。
 */
#include "camera_service.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "esp_board_manager_includes.h"
#include "dev_camera.h"
#include "linux/videodev2.h"
#include "esp_video_ioctl.h"
#include "esp_jpeg_enc.h"

static const char *TAG = "camera";

#define CAM_DEV_NAME       "camera"
#define CAM_BUF_COUNT      2
#define CAM_DQBUF_TIMEOUT  200          /* ms */
#define CAM_TASK_STACK     (12 * 1024)
#define CAM_TASK_PRIO      3
#define CAM_TASK_CORE      0
#define CAM_JPEG_QUALITY   80
#define CAM_JPEG_CAP       (256 * 1024)

typedef struct {
    uint8_t *start;
    size_t   length;
} cam_buf_t;

typedef struct {
    int      fd;
    cam_buf_t buf[CAM_BUF_COUNT];
    int      buf_count;
    bool     streaming;
    bool     board_inited;
    bool     uyvy;
    int      stride;
} cam_ctx_t;

static TaskHandle_t  s_task;
static SemaphoreHandle_t s_done_sem;    /* 任务退出信号（stop 等它） */
static QueueHandle_t s_snap_q;

static volatile bool s_stop;
static volatile camera_service_state_t s_state = CAMERA_SERVICE_IDLE;
static char s_error[128] = "";

static uint8_t *s_rgb[2];
static volatile int s_front = -1;
static volatile uint32_t s_seq;

static volatile bool s_snap_req;
static volatile bool s_snap_busy;
static char s_snap_dir[CAMERA_SERVICE_PATH_MAX];

static int  s_next_index;
static bool s_index_ready;

/*
 * sensor 方向控制（见头文件说明）：本板模组旋转 180° 安装，默认两个翻转都开。
 * s_flip_gen 是"改过几次"，工作任务在采集循环里比对 s_flip_applied 后下发；
 * 这样 UI 任务只写标志，SCCB 写寄存器永远只发生在 camera 任务上下文。
 */
static volatile bool     s_vflip = true;
static volatile bool     s_hmirror = true;
static volatile uint32_t s_flip_gen = 1;
static uint32_t          s_flip_applied;

/* ------------------------------------------------------------------ 小工具 */

static void set_error(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_error, sizeof(s_error), fmt, ap);
    va_end(ap);
}

static void set_state(camera_service_state_t st)
{
    s_state = st;
}

/* 把当前 VFLIP/HMIRROR 下发给 sensor（V4L2 user class 控制） */
static esp_err_t apply_flip(int fd)
{
    struct v4l2_ext_control ctrl[2] = {};
    ctrl[0].id = V4L2_CID_VFLIP;
    ctrl[0].value = s_vflip ? 1 : 0;
    ctrl[1].id = V4L2_CID_HFLIP;
    ctrl[1].value = s_hmirror ? 1 : 0;

    struct v4l2_ext_controls ctrls = {};
    ctrls.ctrl_class = V4L2_CTRL_CLASS_USER;
    ctrls.count = 2;
    ctrls.controls = ctrl;
    return ioctl(fd, VIDIOC_S_EXT_CTRLS, &ctrls);
}

/* ------------------------------------------------------------------ 拍照 */

static void scan_index(const char *dir)
{
    s_next_index = 1;

    DIR *d = opendir(dir);
    if (!d) {
        return;
    }
    struct dirent *e;
    int max_idx = 0;
    while ((e = readdir(d)) != NULL) {
        if (strncmp(e->d_name, "IMG_", 4) != 0) {
            continue;
        }
        char *end = NULL;
        unsigned long v = strtoul(e->d_name + 4, &end, 10);
        if (end && *end == '.' && strcmp(end, ".jpg") == 0 && v < 10000 && (int)v > max_idx) {
            max_idx = (int)v;
        }
    }
    closedir(d);
    s_next_index = max_idx + 1;
}

static bool save_snapshot(const char *dir, const uint8_t *src, int stride, bool uyvy,
                          camera_snapshot_result_t *out)
{
    out->ok = false;
    out->path[0] = '\0';
    out->message[0] = '\0';

    if (!dir || !dir[0]) {
        snprintf(out->message, sizeof(out->message), "保存目录为空");
        return false;
    }
    if (mkdir(dir, 0777) != 0 && errno != EEXIST) {
        snprintf(out->message, sizeof(out->message), "无法创建目录（%s）", strerror(errno));
        return false;
    }

    if (!s_index_ready) {
        scan_index(dir);
        s_index_ready = true;
    }

    char path[CAMERA_SERVICE_PATH_MAX];
    snprintf(path, sizeof(path), "%.80s/IMG_%04d.jpg", dir, s_next_index);

    FILE *fp = fopen(path, "wb");
    if (!fp) {
        snprintf(out->message, sizeof(out->message), "保存失败：SD 卡不可用");
        return false;
    }

    const uint8_t *enc_src = src;
    uint8_t *packed = NULL;
    const int row_bytes = CAMERA_SERVICE_WIDTH * 2;
    if (stride != row_bytes) {
        packed = (uint8_t *)heap_caps_aligned_alloc(16, (size_t)row_bytes * CAMERA_SERVICE_HEIGHT,
                                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!packed) {
            snprintf(out->message, sizeof(out->message), "内存不足（打包缓冲）");
            fclose(fp);
            return false;
        }
        for (int y = 0; y < CAMERA_SERVICE_HEIGHT; y++) {
            memcpy(packed + (size_t)y * row_bytes, src + (size_t)y * stride, row_bytes);
        }
        enc_src = packed;
    }

    jpeg_enc_config_t cfg = {};
    cfg.width = CAMERA_SERVICE_WIDTH;
    cfg.height = CAMERA_SERVICE_HEIGHT;
    cfg.src_type = uyvy ? JPEG_PIXEL_FORMAT_CbYCrY : JPEG_PIXEL_FORMAT_YCbYCr;
    cfg.subsampling = JPEG_SUBSAMPLE_422;
    cfg.quality = CAM_JPEG_QUALITY;
    cfg.rotate = JPEG_ROTATE_0D;
    cfg.task_enable = false;

    jpeg_enc_handle_t enc = NULL;
    jpeg_error_t jret = jpeg_enc_open(&cfg, &enc);
    if (jret != JPEG_ERR_OK) {
        snprintf(out->message, sizeof(out->message), "JPEG 编码器启动失败（%d）", (int)jret);
        goto fail;
    }

    {
        uint8_t *outbuf = (uint8_t *)heap_caps_malloc(CAM_JPEG_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!outbuf) {
            snprintf(out->message, sizeof(out->message), "内存不足（JPEG 输出缓冲）");
            jpeg_enc_close(enc);
            goto fail;
        }

        int out_len = 0;
        jret = jpeg_enc_process(enc, enc_src, row_bytes * CAMERA_SERVICE_HEIGHT,
                                outbuf, CAM_JPEG_CAP, &out_len);
        if (jret != JPEG_ERR_OK || out_len <= 0) {
            snprintf(out->message, sizeof(out->message), "JPEG 编码失败（%d）", (int)jret);
            free(outbuf);
            jpeg_enc_close(enc);
            goto fail;
        }

        size_t wr = fwrite(outbuf, 1, (size_t)out_len, fp);
        free(outbuf);
        jpeg_enc_close(enc);

        if (wr != (size_t)out_len) {
            snprintf(out->message, sizeof(out->message), "写卡失败（SD 卡被拔出？）");
            goto fail;
        }
    }

    if (fclose(fp) != 0) {
        snprintf(out->message, sizeof(out->message), "关闭文件失败");
        return false;
    }

    s_next_index++;
    out->ok = true;
    snprintf(out->path, sizeof(out->path), "%s", path);
    if (packed) {
        heap_caps_free(packed);
    }
    return true;

fail:
    fclose(fp);
    if (packed) {
        heap_caps_free(packed);
    }
    return false;
}

/* ------------------------------------------------------------------ 预览转换 */

/*
 * YUV422 → RGB565（BT.601 全范围，与 V4L2 默认 quantization=DEFAULT 的
 * esp_video DVP 转换口径一致）。每 4 字节两个像素，YUYV / UYVY 只是分量顺序。
 * 用整数定点：91881≈1.402*65536，22554≈0.344*65536，46802≈0.714*65536，
 * 116130≈1.772*65536。
 */
static void yuv422_to_rgb565(const uint8_t *src, int stride, uint16_t *dst, int w, int h, bool uyvy)
{
    for (int y = 0; y < h; y++) {
        const uint8_t *s = src + (size_t)y * stride;
        uint16_t *d = dst + (size_t)y * w;
        for (int x = 0; x < w; x += 2) {
            int y0, y1, u, v;
            if (uyvy) {
                u  = s[0];
                y0 = s[1];
                v  = s[2];
                y1 = s[3];
            } else {
                y0 = s[0];
                u  = s[1];
                y1 = s[2];
                v  = s[3];
            }
            s += 4;

            const int du = u - 128;
            const int dv = v - 128;
            const int rv = (91881 * dv) >> 16;
            const int gu = (22554 * du) >> 16;
            const int gv = (46802 * dv) >> 16;
            const int bv = (116130 * du) >> 16;

            int r = y0 + rv;
            int g = y0 - gu - gv;
            int b = y0 + bv;
            r = r < 0 ? 0 : (r > 255 ? 255 : r);
            g = g < 0 ? 0 : (g > 255 ? 255 : g);
            b = b < 0 ? 0 : (b > 255 ? 255 : b);
            *d++ = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));

            r = y1 + rv;
            g = y1 - gu - gv;
            b = y1 + bv;
            r = r < 0 ? 0 : (r > 255 ? 255 : r);
            g = g < 0 ? 0 : (g > 255 ? 255 : g);
            b = b < 0 ? 0 : (b > 255 ? 255 : b);
            *d++ = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
        }
    }
}

/* ------------------------------------------------------------------ V4L2 打开/关闭 */

static esp_err_t camera_open(cam_ctx_t *ctx)
{
    if (!esp_board_manager_check_name(CAM_DEV_NAME)) {
        set_error("板级配置里没有 camera 设备");
        return ESP_ERR_NOT_FOUND;
    }

    esp_err_t ret = esp_board_manager_init_device_by_name(CAM_DEV_NAME);
    if (ret != ESP_OK) {
        set_error("摄像头初始化失败（%s）", esp_err_to_name(ret));
        return ret;
    }
    ctx->board_inited = true;

    dev_camera_handle_t *handle = NULL;
    ret = esp_board_manager_get_device_handle(CAM_DEV_NAME, (void **)&handle);
    if (ret != ESP_OK || !handle || !handle->dev_path) {
        set_error("获取摄像头设备失败（%s）", esp_err_to_name(ret));
        return (ret == ESP_OK) ? ESP_FAIL : ret;
    }

    ctx->fd = open(handle->dev_path, O_RDWR);
    if (ctx->fd < 0) {
        set_error("打开 %s 失败（%s）", handle->dev_path, strerror(errno));
        return ESP_FAIL;
    }

    /* 1) 在 sensor 支持的档位里找 640x480 YUV422 */
    esp_cam_sensor_format_t chosen = {};
    bool chosen_found = false;
    for (uint32_t i = 0;; i++) {
        struct v4l2_sensor_format_enum se = {};
        se.index = i;
        if (ioctl(ctx->fd, VIDIOC_ENUM_SENSOR_FMT, &se) != 0) {
            break;
        }
        if (se.format.width == CAMERA_SERVICE_WIDTH && se.format.height == CAMERA_SERVICE_HEIGHT &&
            (se.format.format == ESP_CAM_SENSOR_PIXFORMAT_YUV422_YUYV ||
             se.format.format == ESP_CAM_SENSOR_PIXFORMAT_YUV422)) {
            chosen = se.format;   /* 必须拷贝：se 是本次循环的栈对象 */
            chosen_found = true;
            break;
        }
    }
    if (!chosen_found) {
        set_error("摄像头没有 640x480 YUV422 档（请检查 sensor 驱动配置）");
        return ESP_ERR_NOT_SUPPORTED;
    }

    if (ioctl(ctx->fd, VIDIOC_S_SENSOR_FMT, &chosen) != 0) {
        set_error("切换摄像头到 640x480 失败（%s）", strerror(errno));
        return ESP_FAIL;
    }

    /* 2) 选 V4L2 FOURCC：驱动当前 sensor 档位支持的 YUYV / UYVY */
    uint32_t fourcc = 0;
    for (uint32_t i = 0;; i++) {
        struct v4l2_fmtdesc fd = {};
        fd.index = i;
        fd.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        if (ioctl(ctx->fd, VIDIOC_ENUM_FMT, &fd) != 0) {
            break;
        }
        if (fd.pixelformat == V4L2_PIX_FMT_YUYV || fd.pixelformat == V4L2_PIX_FMT_UYVY) {
            fourcc = fd.pixelformat;
            break;
        }
    }
    if (!fourcc) {
        set_error("摄像头没有 YUYV/UYVY 输出格式");
        return ESP_ERR_NOT_SUPPORTED;
    }
    ctx->uyvy = (fourcc == V4L2_PIX_FMT_UYVY);

    /* 3) 设置采集缓冲格式 */
    struct v4l2_format fmt = {};
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    fmt.fmt.pix.width = CAMERA_SERVICE_WIDTH;
    fmt.fmt.pix.height = CAMERA_SERVICE_HEIGHT;
    fmt.fmt.pix.pixelformat = fourcc;
    fmt.fmt.pix.field = V4L2_FIELD_NONE;
    if (ioctl(ctx->fd, VIDIOC_S_FMT, &fmt) != 0) {
        set_error("设置 640x480 采集格式失败（%s）", strerror(errno));
        return ESP_FAIL;
    }
    if (fmt.fmt.pix.width != CAMERA_SERVICE_WIDTH || fmt.fmt.pix.height != CAMERA_SERVICE_HEIGHT) {
        set_error("摄像头协商结果不是 640x480（%ux%u）", fmt.fmt.pix.width, fmt.fmt.pix.height);
        return ESP_FAIL;
    }
    ctx->stride = (int)fmt.fmt.pix.bytesperline;
    if (ctx->stride < CAMERA_SERVICE_WIDTH * 2) {
        ctx->stride = CAMERA_SERVICE_WIDTH * 2;
    }

    /* 3.5) sensor 方向：必须在 S_SENSOR_FMT 之后、STREAMON 之前下发，
     *      否则 sensor 的格式寄存器表会把翻转位重置掉。 */
    {
        uint32_t gen = s_flip_gen;
        esp_err_t fret = apply_flip(ctx->fd);
        if (fret != ESP_OK) {
            ESP_LOGW(TAG, "sensor flip control failed: %s", esp_err_to_name(fret));
        }
        s_flip_applied = gen;
    }

    /* 4) DQBUF 超时：让 stop 最迟 200 ms 就能退出 */
    struct timeval tv = {};
    tv.tv_sec = 0;
    tv.tv_usec = CAM_DQBUF_TIMEOUT * 1000;
    (void)ioctl(ctx->fd, VIDIOC_S_DQBUF_TIMEOUT, &tv);

    /* 5) 缓冲 */
    struct v4l2_requestbuffers req = {};
    req.count = CAM_BUF_COUNT;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (ioctl(ctx->fd, VIDIOC_REQBUFS, &req) != 0 || req.count == 0) {
        set_error("申请摄像头缓冲失败（%s）", strerror(errno));
        return ESP_FAIL;
    }
    if (req.count > CAM_BUF_COUNT) {
        set_error("摄像头缓冲数量异常（%u）", (unsigned)req.count);
        return ESP_FAIL;
    }
    ctx->buf_count = (int)req.count;

    for (int i = 0; i < ctx->buf_count; i++) {
        struct v4l2_buffer buf = {};
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        if (ioctl(ctx->fd, VIDIOC_QUERYBUF, &buf) != 0) {
            set_error("查询摄像头缓冲失败");
            return ESP_FAIL;
        }
        void *p = mmap(NULL, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, ctx->fd, buf.m.offset);
        if (p == MAP_FAILED) {
            set_error("映射摄像头缓冲失败");
            return ESP_FAIL;
        }
        ctx->buf[i].start = (uint8_t *)p;
        ctx->buf[i].length = buf.length;
        if (ioctl(ctx->fd, VIDIOC_QBUF, &buf) != 0) {
            set_error("摄像头缓冲入队失败");
            return ESP_FAIL;
        }
    }

    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(ctx->fd, VIDIOC_STREAMON, &type) != 0) {
        set_error("启动摄像头失败（%s）", strerror(errno));
        return ESP_FAIL;
    }
    ctx->streaming = true;

    ESP_LOGI(TAG, "streaming %dx%d %s stride=%d bufs=%d",
             CAMERA_SERVICE_WIDTH, CAMERA_SERVICE_HEIGHT,
             ctx->uyvy ? "UYVY" : "YUYV", ctx->stride, ctx->buf_count);
    return ESP_OK;
}

static void camera_close(cam_ctx_t *ctx)
{
    if (ctx->fd >= 0) {
        if (ctx->streaming) {
            int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            (void)ioctl(ctx->fd, VIDIOC_STREAMOFF, &type);
            ctx->streaming = false;
        }
        for (int i = 0; i < ctx->buf_count; i++) {
            if (ctx->buf[i].start) {
                munmap(ctx->buf[i].start, ctx->buf[i].length);
                ctx->buf[i].start = NULL;
            }
        }
        close(ctx->fd);
        ctx->fd = -1;
    }
    if (ctx->board_inited) {
        esp_err_t ret = esp_board_manager_deinit_device_by_name(CAM_DEV_NAME);
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "camera deinit failed: %s", esp_err_to_name(ret));
        }
        ctx->board_inited = false;
    }
}

/* ------------------------------------------------------------------ 采集循环 */

static void publish_frame(cam_ctx_t *ctx, const uint8_t *src, size_t bytesused)
{
    if (bytesused < (size_t)ctx->stride * CAMERA_SERVICE_HEIGHT) {
        return;
    }

    int next = (s_front == 0) ? 1 : 0;
    if (s_front < 0) {
        next = 0;
    }
    yuv422_to_rgb565(src, ctx->stride, (uint16_t *)s_rgb[next],
                     CAMERA_SERVICE_WIDTH, CAMERA_SERVICE_HEIGHT, ctx->uyvy);
    s_front = next;
    uint32_t seq = s_seq;
    s_seq = seq + 1;
}

/* ------------------------------------------------------------------ 任务 */

static void camera_task(void *arg)
{
    (void)arg;
    cam_ctx_t ctx = {};
    ctx.fd = -1;

    esp_err_t err = camera_open(&ctx);
    if (err != ESP_OK) {
        camera_close(&ctx);
        set_state(CAMERA_SERVICE_ERROR);
        xSemaphoreGive(s_done_sem);
        vTaskDeleteWithCaps(NULL);   /* WithCaps 栈必须用对应的删除 API 释放 */
        return;
    }

    set_state(CAMERA_SERVICE_STREAMING);
    const size_t frame_bytes = (size_t)ctx.stride * CAMERA_SERVICE_HEIGHT;
    int err_streak = 0;

    while (!s_stop) {
        if (s_flip_gen != s_flip_applied) {
            uint32_t gen = s_flip_gen;
            esp_err_t fret = apply_flip(ctx.fd);
            if (fret != ESP_OK) {
                ESP_LOGW(TAG, "apply flip failed: %s", esp_err_to_name(fret));
            }
            s_flip_applied = gen;
        }

        struct v4l2_buffer buf = {};
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;

        if (ioctl(ctx.fd, VIDIOC_DQBUF, &buf) != 0) {
            if (s_stop) {
                break;
            }
            if (errno == EAGAIN || errno == ETIMEDOUT || errno == EINTR) {
                continue;
            }
            if (++err_streak > 50) {
                set_error("读取摄像头画面失败（%s）", strerror(errno));
                set_state(CAMERA_SERVICE_ERROR);
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        err_streak = 0;

        const uint8_t *src = ctx.buf[buf.index].start;
        const bool good = (buf.flags & V4L2_BUF_FLAG_DONE) && buf.bytesused >= frame_bytes;

        if (good) {
            publish_frame(&ctx, src, buf.bytesused);

            if (s_snap_req) {
                s_snap_req = false;

                camera_snapshot_result_t res;
                memset(&res, 0, sizeof(res));
                if (save_snapshot(s_snap_dir, src, ctx.stride, ctx.uyvy, &res)) {
                    ESP_LOGI(TAG, "saved %s", res.path);
                } else {
                    ESP_LOGW(TAG, "snapshot failed: %s", res.message);
                }
                s_snap_busy = false;
                (void)xQueueSend(s_snap_q, &res, 0);
            }
        }

        if (ioctl(ctx.fd, VIDIOC_QBUF, &buf) != 0) {
            set_error("归还摄像头缓冲失败");
            set_state(CAMERA_SERVICE_ERROR);
            break;
        }
    }

    camera_close(&ctx);
    if (s_state != CAMERA_SERVICE_ERROR) {
        set_state(CAMERA_SERVICE_IDLE);
    }
    xSemaphoreGive(s_done_sem);
    vTaskDeleteWithCaps(NULL);   /* WithCaps 栈必须用对应的删除 API 释放 */
}

/* ------------------------------------------------------------------ 对外 */

esp_err_t camera_service_start(void)
{
    if (s_task) {
        return ESP_OK;
    }
    if (s_state == CAMERA_SERVICE_STARTING || s_state == CAMERA_SERVICE_STREAMING) {
        return ESP_OK;
    }

    set_error("");
    s_stop = false;
    s_seq = 0;
    s_front = -1;
    s_snap_req = false;
    s_snap_busy = false;
    s_snap_dir[0] = '\0';
    s_index_ready = false;

    const size_t bytes = (size_t)CAMERA_SERVICE_WIDTH * CAMERA_SERVICE_HEIGHT * 2;
    if (!s_rgb[0]) {
        s_rgb[0] = (uint8_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (!s_rgb[1]) {
        s_rgb[1] = (uint8_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (!s_rgb[0] || !s_rgb[1]) {
        set_error("内存不足：无法分配预览缓冲");
        set_state(CAMERA_SERVICE_ERROR);
        return ESP_ERR_NO_MEM;
    }

    if (!s_snap_q) {
        s_snap_q = xQueueCreate(1, sizeof(camera_snapshot_result_t));
    }
    if (!s_done_sem) {
        s_done_sem = xSemaphoreCreateBinary();
    }
    if (!s_snap_q || !s_done_sem) {
        set_error("内存不足：无法创建摄像头同步对象");
        set_state(CAMERA_SERVICE_ERROR);
        return ESP_ERR_NO_MEM;
    }

    set_state(CAMERA_SERVICE_STARTING);
    /* 栈放 PSRAM：拍照任务只碰 V4L2 / JPEG / SD 文件，不调 NVS / spi_flash，
     * 不会在关 cache 的窗口里访问栈；这样相机打开时不再抢 12 KB 内部 RAM。 */
    if (xTaskCreatePinnedToCoreWithCaps(camera_task, "camera", CAM_TASK_STACK, NULL,
                                        CAM_TASK_PRIO, &s_task, CAM_TASK_CORE,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        s_task = NULL;
        set_error("创建摄像头任务失败");
        set_state(CAMERA_SERVICE_ERROR);
        return ESP_FAIL;
    }
    return ESP_OK;
}

void camera_service_stop(void)
{
    if (s_task) {
        s_stop = true;
        if (xSemaphoreTake(s_done_sem, pdMS_TO_TICKS(5000)) != pdTRUE) {
            ESP_LOGE(TAG, "camera task did not exit in 5 s (keep buffers)");
            return;
        }
        s_task = NULL;
    }

    if (s_snap_q) {
        vQueueDelete(s_snap_q);
        s_snap_q = NULL;
    }
    if (s_done_sem) {
        vSemaphoreDelete(s_done_sem);
        s_done_sem = NULL;
    }
    if (s_rgb[0]) {
        heap_caps_free(s_rgb[0]);
        s_rgb[0] = NULL;
    }
    if (s_rgb[1]) {
        heap_caps_free(s_rgb[1]);
        s_rgb[1] = NULL;
    }

    s_front = -1;
    s_seq = 0;
    s_snap_req = false;
    s_snap_busy = false;
    set_state(CAMERA_SERVICE_IDLE);
}

camera_service_state_t camera_service_state(void)
{
    return s_state;
}

const char *camera_service_error(void)
{
    return s_error;
}

uint32_t camera_service_seq(void)
{
    return s_seq;
}

int camera_service_front(void)
{
    return s_front;
}

const uint8_t *camera_service_buffer(int slot)
{
    if (slot < 0 || slot > 1) {
        return NULL;
    }
    return s_rgb[slot];
}

void camera_service_set_vflip(bool on)
{
    if (s_vflip != on) {
        s_vflip = on;
        uint32_t gen = s_flip_gen;
        s_flip_gen = gen + 1;
    }
}

void camera_service_set_hmirror(bool on)
{
    if (s_hmirror != on) {
        s_hmirror = on;
        uint32_t gen = s_flip_gen;
        s_flip_gen = gen + 1;
    }
}

bool camera_service_vflip(void)
{
    return s_vflip;
}

bool camera_service_hmirror(void)
{
    return s_hmirror;
}

bool camera_service_snapshot_request(const char *dir)
{
    if (s_state != CAMERA_SERVICE_STREAMING || !dir || !dir[0]) {
        return false;
    }
    if (s_snap_busy) {
        return false;
    }
    snprintf(s_snap_dir, sizeof(s_snap_dir), "%s", dir);
    s_snap_busy = true;
    s_snap_req = true;
    return true;
}

bool camera_service_snapshot_busy(void)
{
    return s_snap_busy;
}

bool camera_service_snapshot_poll(camera_snapshot_result_t *out)
{
    if (!out || !s_snap_q) {
        return false;
    }
    return xQueueReceive(s_snap_q, out, 0) == pdTRUE;
}