/*
 * camera_service.h —— 板载 DVP 摄像头服务（预览 + 拍照）
 *
 * 职责：
 *   1) 通过 esp_board_manager 的 camera 设备初始化 esp_video（自动识别
 *      OV3660 / SC101IOT），把 sensor 切到 **640x480 YUV422**；
 *   2) 后台任务持续 DQBUF，把 YUYV/UYVY 转成 RGB565 供 LVGL 预览
 *      （转换在 core 0 的工作任务里做，绝不在 LVGL 任务里做）；
 *   3) 按 App 的请求，把当前帧用 esp_new_jpeg 编码成 640x480 的 JPG，
 *      写到调用方给的目录（相机 App 传 /sdcard/camera）。
 *
 * 线程/内存约定：
 *   - 本服务自己起任务（core 0），对外接口可以在 LVGL 任务调用，但
 *     camera_service_start()/stop() 会阻塞（stop 最多等 5 s），不要在
 *     高频路径里调；
 *   - 预览缓冲是两块 PSRAM 的 RGB565（2 × 640×480×2 B），双缓冲交替发布；
 *   - 拍照结果通过队列交回 UI，服务不直接调用 LVGL。
 *
 * 为什么用 640x480 YUV 而不是 sensor 的 JPEG 输出：
 *   OV3660 有硬件 JPEG 档，但 SC101IOT 只有 YUV422；本板两种模组都可能装，
 *   统一走 YUV → esp_new_jpeg 软件编码，两条硬件路径行为一致，也保证输出
 *   就是 640x480 的 JPG（sensor JPEG 的 DHT/尺寸还依赖具体档位）。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 与 assets/icons/icons.txt 里的 camera_logo 无关，这是采集格式，固定值 */
#define CAMERA_SERVICE_WIDTH   640
#define CAMERA_SERVICE_HEIGHT  480
#define CAMERA_SERVICE_PATH_MAX 96

typedef enum {
    CAMERA_SERVICE_IDLE = 0,
    CAMERA_SERVICE_STARTING,
    CAMERA_SERVICE_STREAMING,
    CAMERA_SERVICE_ERROR,
} camera_service_state_t;

typedef struct {
    bool      ok;                          /* true = 已写盘 */
    char      path[CAMERA_SERVICE_PATH_MAX]; /* 成功时的完整路径 */
    char      message[96];                 /* 失败原因（中文，可直接上屏） */
} camera_snapshot_result_t;

/*
 * 启动/停止。start() 只负责分配缓冲并拉起工作任务，**不等 sensor 出图**；
 * 是否就绪看 camera_service_state()。重复调用是安全的。
 * stop() 会等任务退出、关闭 /dev/video 并 deinit 板级 camera 设备。
 */
esp_err_t camera_service_start(void);
void      camera_service_stop(void);

camera_service_state_t camera_service_state(void);

/* 最近一次失败原因（state == ERROR 时有效），永不返回 NULL */
const char *camera_service_error(void);

/* 预览帧序号（每转换完一帧 +1）与当前前缓冲下标（0/1，未出图为 -1） */
uint32_t camera_service_seq(void);
int      camera_service_front(void);

/*
 * 画面方向（sensor 级 VFLIP/HFLIP，预览与拍照同时生效）。
 *
 * 本板摄像头模组在结构上是**旋转 180°** 安装的：默认 VFLIP=1、HFLIP=1
 * （两次翻转 = 180° 旋转），这样预览和 JPG 都是正的、不镜像。
 * 相机页面右上角的「上下 / 镜像」开关就是改这两个值；运行中切换会在下一帧生效。
 *
 * 为什么不在软件里翻 RGB565 / JPEG：
 *   OV3660 和 SC101IOT 的驱动都实现了 VFLIP/HMIRROR 寄存器（见 esp_cam_sensor），
 *   sensor 级翻转对预览、JPEG 编码、帧率都没有额外代价，也不会让两路画面不一致。
 */
void camera_service_set_vflip(bool on);
void camera_service_set_hmirror(bool on);
bool camera_service_vflip(void);
bool camera_service_hmirror(void);

/* 双缓冲的某一块 RGB565 数据；未分配时返回 NULL */
const uint8_t *camera_service_buffer(int slot);

/*
 * 异步拍照：把下一帧（最多等一个 DQBUF 周期）编码成 JPG 存到 dir 下，
 * 文件名为 IMG_0001.jpg 递增。busy 期间再次请求返回 false。
 */
bool camera_service_snapshot_request(const char *dir);
bool camera_service_snapshot_busy(void);

/*
 * 取拍照结果（非阻塞）。返回 true 表示取到一条；结果只交付一次。
 * 没插卡 / 打开文件失败 / 编码失败都会通过 result->ok = false + message 返回。
 */
bool camera_service_snapshot_poll(camera_snapshot_result_t *out);

#ifdef __cplusplus
}
#endif