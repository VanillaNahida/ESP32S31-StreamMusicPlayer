/* 媒体解码的大块临时缓冲优先使用 PSRAM。 */
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 大块临时缓冲：PSRAM 优先，失败退回内部 RAM；两者都失败返回 NULL。 */
void *mm_alloc_big(size_t size);

#ifdef __cplusplus
}
#endif
