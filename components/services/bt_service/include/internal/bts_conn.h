/* A2DP 连接状态和重连控制。 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 受理一次连接请求：内部会"停查询 / 断旧对端 / 延时 → 发起 / 超时 / 重试"。
 * 返回 ESP_OK             = 已受理（可能还在准备阶段，UI 立刻可以画"连接中"）
 * 返回 ESP_ERR_INVALID_STATE = 未就绪，或正在连同一台（UI 提示"正在连接，请稍后再试"） */
esp_err_t bts_conn_request(const uint8_t bda[6]);

/* 连接成功：清目标、停定时器（bts_events 在 connected=true 时调） */
void bts_conn_on_connected(const uint8_t bda[6]);

/* 断开事件：返回 true = 已由状态机处理（调用方不要再把 bts_state 改成 READY），
 * false = 普通掉线/主动断开，按原逻辑走（bts_events 在 connected=false 时调） */
bool bts_conn_on_disconnected(const uint8_t bda[6]);

/* 关开关 / deinit：作废在途的超时与重试，别让定时器去戳已经 deinit 的协议栈 */
void bts_conn_cancel(void);

/* 查询：是否在"连接中"（含准备/重试等待） */
bool bts_conn_is_busy(void);
/* 查询：正在连（或刚失败）的目标 BDA，没有则 NULL */
const uint8_t *bts_conn_target(void);
/* 查询：失败原因短句（"连接超时" / "连接失败"…），非失败态为空串 */
const char *bts_conn_error_str(void);

#ifdef __cplusplus
}
#endif
