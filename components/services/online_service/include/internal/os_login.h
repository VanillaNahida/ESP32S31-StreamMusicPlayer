/* 网易云登录凭证加载和持久化。 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 用内置 cookie 填内存 cookie（返回是否成功 = 拿到了 MUSIC_U）。
 * 只取 MUSIC_U / __csrf：服务端 util/request.js 是 `if (!processedCookie.MUSIC_U)
 * 就按游客返回`，其余统计类 cookie（_ga / sensorsdata / 一堆 _ntes_*）它不需要。
 */
bool os_cookie_builtin_load(void);

/* 懒加载 cookie（latch：失败也会置位，见头文件说明），init 里先调一次 */
void os_cookie_load(void);

/* 压缩 cookie：`NAME=VALUE; NAME=VALUE`（去属性、同名取最后、MUSIC_U/__csrf 优先）。
 * 纯逻辑，可 host 单测。 */
void os_cookie_compact(const char *raw, char *out, size_t cap);

/* 从原始 cookie 串里挑出 `NAME=VALUE`（按名字精确提取，与项数和顺序无关）。
 * 返回写入长度（0 = 没找到）。纯逻辑，可 host 单测。 */
size_t os_cookie_pick(const char *raw, const char *name, char *out, size_t cap);

/* 存 cookie：压缩后写内存 + 完整原始串写 NVS（'online'/'netck'，blob），
 * 并打 raw→compact 字节数。不再写 SD 卡。 */
void os_cookie_save(const char *cookie);

/* 昵称（NVS 持久化，懒加载）：读 */
void os_nick_load(void);

#ifdef __cplusplus
}
#endif
