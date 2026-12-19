/* 解析播放地址重定向并获取流信息。 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* MP3 帧头 → 码率(bps)，解析失败返回 0。表格照 ISO/IEC 11172-3 Layer III。 */
int os_mp3_bitrate_bps(const uint8_t *p, size_t n);

#ifdef __cplusplus
}
#endif
