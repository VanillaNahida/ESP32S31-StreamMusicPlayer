/* 蓝牙 A2DP 源初始化和设备管理。 */
#include "bt_service.h"

#include <stdio.h>

#include "esp_log.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_bt_api.h"
#include "esp_bt_audio.h"
#include "esp_bt_audio_host.h"
#include "esp_bt_audio_classic.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "bts_audio.h"
#include "bts_conn.h"
#include "bts_events.h"
#include "bts_feed.h"
#include "bts_settings.h"
#include "bts_state.h"
#include "bts_volume.h"

static const char *TAG = "bt_svc";   /* 与拆分前一致：日志里仍显示 bt_svc */

#define DEV_NAME        "KORVO-1 音乐播放器"   /* 对端看到的蓝牙名 */
#define PIN_CODE        "0000"

/* 对外接口 */

esp_err_t bt_service_init(void)
{
    if (bts_inited) {
        return ESP_OK;
    }
    /* 先读开关与"上次设备"：开关关着就整个不初始化（射频与内存都不占） */
    bts_settings_load();
    if (!bts_enabled) {
        ESP_LOGI(TAG, "bt disabled by switch, skip init");
        bts_state = BT_ST_UNINIT;
        return ESP_ERR_INVALID_STATE;
    }
    /* 经典蓝牙要求控制器启用 BR/EDR。 */
#if !CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY
    ESP_LOGE(TAG, "控制器不是 BR/EDR Only 模式（CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY 未开），"
                  "经典蓝牙/A2DP 无法工作");
#endif

    /* 1) 控制器：经典蓝牙（esp_bt_audio 的 host 不负责这一步） */
    esp_bt_controller_config_t ccfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ESP_LOGI(TAG, "bt init 1/3: controller init");
    esp_err_t ret = esp_bt_controller_init(&ccfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "controller init: %s", esp_err_to_name(ret));
        bts_state = BT_ST_FAILED;
        return ret;
    }
    ESP_LOGI(TAG, "bt init 2/3: controller enable (classic)");
    ret = esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "controller enable: %s", esp_err_to_name(ret));
        bts_state = BT_ST_FAILED;
        return ret;
    }

    /* 2) PCM 缓冲 + 喂数据任务（先建好，流一起来就能用） */
    ret = bts_feed_start();            /* PSRAM 优先，失败退回内部 RAM；已经建过就跳过 */
    if (ret != ESP_OK) {
        bts_state = BT_ST_FAILED;
        return ret;
    }

    /* 3) Bluedroid + A2DP Source（esp_bt_audio 一把做完） */
    esp_bt_audio_host_bluedroid_cfg_t host_cfg = ESP_BT_AUDIO_HOST_BLUEDROID_CFG_DEFAULT();
    snprintf(host_cfg.dev_name, sizeof(host_cfg.dev_name), "%s", DEV_NAME);
    host_cfg.pin_type = ESP_BT_PIN_TYPE_FIXED;
    snprintf((char *)host_cfg.pin_code, sizeof(host_cfg.pin_code), "%s", PIN_CODE);
    /* IO_CAP_NONE = Just Works：耳机/音箱常见的无码配对 */
    host_cfg.iocap = ESP_BT_IO_CAP_NONE;

    esp_bt_audio_config_t cfg = {};
    cfg.host_config   = &host_cfg;
    cfg.event_cb      = bts_audio_event_cb;
    cfg.event_user_ctx = NULL;
    /* A2DP 发送音频，AVRCP Controller 负责对端绝对音量控制。 */
    cfg.classic.roles = ESP_BT_AUDIO_CLASSIC_ROLE_A2DP_SRC |
                        ESP_BT_AUDIO_CLASSIC_ROLE_AVRC_CT;
    /* 发送任务：钉 core 0（core 1 是 LVGL），优先级 5、栈 4 KB */
    cfg.classic.a2dp_src_send_task_core_id    = 0;
    cfg.classic.a2dp_src_send_task_prio       = 5;
    cfg.classic.a2dp_src_send_task_stack_size = 4096;

    /* 与 BTC 同核且优先级较低，确保初始化事件在 SEP 注册前处理完成。 */
    ESP_LOGI(TAG, "bt init 3/3: bluedroid + A2DP source host");
    ret = esp_bt_audio_init(&cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "esp_bt_audio_init: %s", esp_err_to_name(ret));
        bts_state = BT_ST_FAILED;
        return ret;
    }

    bts_volume_reset();     /* 新协议栈：AVRCP 绝对音量还没连上，先按不可用算 */
    bt_service_refresh_bonded();
    bts_state   = BT_ST_READY;
    bts_inited  = true;    /* 只有真正成功才算初始化过，失败允许重试 */
    ESP_LOGI(TAG, "bt audio ready (A2DP source), %u bonded", (unsigned)bts_bonded_count);

    /* 开机自动连上次用过的设备（需求）；没有记录就什么都不做 */
    bts_auto_connect_arm();
    return ESP_OK;
}

/* 总开关 */

bool bt_service_is_enabled(void)
{
    /* 首次查询时懒加载 NVS：UI 在服务尚未 init 时也要能显示正确的开关状态 */
    if (!bts_settings_loaded) {
        bts_settings_load();
        bts_settings_loaded = true;
    }
    return bts_enabled;
}

esp_err_t bt_service_set_enabled(bool on)
{
    if (on == bts_enabled) {
        return ESP_OK;
    }
    bts_enabled = on;
    bts_settings_save_enabled(on);
    ESP_LOGI(TAG, "bt switch -> %s", on ? "on" : "off");
    if (on) {
        /* 等待蓝牙协议栈完成异步清理后再初始化。 */
        vTaskDelay(pdMS_TO_TICKS(300));
        return bt_service_init();
    }
    const esp_err_t ret = bt_service_deinit();
    vTaskDelay(pdMS_TO_TICKS(100));      /* 让控制器 deinit 收尾，别立刻又 init */
    return ret;
}

/*
 * 关掉蓝牙：拆掉数据通路（feed 任务 + PCM 缓冲 + 编码器）→
 * esp_bt_audio_deinit()（内含 Bluedroid disable/deinit 与 profile 清理）→
 * 控制器 disable/deinit。
 *
 * 注意不要调 esp_bt_mem_release()：那会把控制器的内存永久归还，
 * 之后再也 init 不回来，而需求是"开关能来回切"。
 */
esp_err_t bt_service_deinit(void)
{
    bts_auto_connect_stop();
    /* 先把连接状态机停掉：在途的"15 s 超时 / 1.5 s 重试"定时器会在 esp_timer 任务里
     * 调 esp_bt_audio_*，而下面马上要 deinit 协议栈 —— 不停就是拿定时器戳已释放的栈 */
    bts_conn_cancel();
    if (!bts_inited && !bts_feed_created()) {
        bts_state = BT_ST_UNINIT;
        return ESP_OK;
    }

    bts_streaming = false;
    bts_connected = false;
    bts_stream    = NULL;
    bts_state     = BT_ST_UNINIT;
    bts_volume_reset();     /* 协议栈要拆了：AVRCP 绝对音量不可用 → 退回软件缩放 */

    /* 先停止发送任务，再释放它使用的编码器。 */
    bts_feed_stop();        /* 删 feed 任务，再删 PCM 环形缓冲 */
    bts_audio_close();      /* 关 SBC 编码器 / ASRC，释放帧缓冲与暂存 */

    if (bts_inited) {
        esp_bt_audio_deinit();          /* 协议栈 + profiles（内部会 disable/deinit Bluedroid） */
        bts_inited = false;
    }
    esp_bt_controller_disable();
    esp_bt_controller_deinit();
    ESP_LOGI(TAG, "bt deinit (switch off)");
    return ESP_OK;
}
