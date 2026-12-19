/* 音量、曲目和进度延迟写入 NVS，避免频繁擦写。 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 路径缓冲：与 storage_service.h 的 STORAGE_PATH_MAX 一致（FATFS 长文件名上界） */
#define PLAY_STATE_PATH_MAX   512

/* 没有记忆时用的默认音量 */
#define PLAY_STATE_VOL_DEFAULT  55

/* 初始化（幂等；内部会按需 nvs_flash_init）。必须在 audio_service_init() 之前调，
 * 音量才能一开机就是记忆值。 */
esp_err_t play_state_init(void);

/* 音量 */

/* 取记忆音量；没有记录时返回 fallback */
int  play_state_volume_get(int fallback);
/* 记音量（RAM 立即生效，落盘防抖） */
void play_state_volume_set(int percent);

/* 曲目 / 进度 */

/*
 * 取上次记忆的曲目与进度。返回 ESP_OK 表示有记录（path 已写入、pos_ms 已填）；
 * 没有记录返回 ESP_ERR_NOT_FOUND。
 */
esp_err_t play_state_track_get(char *path, size_t cap, uint32_t *pos_ms);

/* 记"当前曲目 + 已播进度"（RAM 立即生效，落盘防抖） */
void play_state_track_set(const char *path, uint32_t pos_ms);

/* 清掉曲目记忆（曲目被删/队列已空时用） */
void play_state_track_clear(void);

/* 立刻把待写状态落盘（暂停 / 停止 / 换曲 / 退出播放页等时机调） */
void play_state_commit(void);

#ifdef __cplusplus
}
#endif
