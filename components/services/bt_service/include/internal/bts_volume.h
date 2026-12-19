/* AVRCP 绝对音量同步。对端不支持时由输出层调节 PCM。 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "bt_service.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 清掉"AVRCP 可用"标记（断开/关机时调），保留应用设定的音量值 */
void bts_volume_reset(void);

/* 应用要改音量（0~100）：缓存 + 立刻发给对端（没连上就只缓存，连上后再发） */
void bts_volume_set(int percent);

/* 把缓存的音量再发一次：A2DP 流启动、或刚从扬声器切到蓝牙时调 */
void bts_volume_reapply(void);

/* 对端通过 AVRCP 改了音量（事件回调里调）：同步缓存并通知上层 */
void bts_volume_on_peer(int percent);

int  bts_volume_get(void);
bool bts_volume_avrcp_ok(void);

/* 上层注册的"对端改了音量"回调（跑在蓝牙栈任务上下文） */
typedef void (*bts_volume_cb_t)(int percent, void *user);
void bts_volume_set_peer_cb(bts_volume_cb_t cb, void *user);

#ifdef __cplusplus
}
#endif
