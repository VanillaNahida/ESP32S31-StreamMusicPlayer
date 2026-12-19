/* 字节序 / ID3 synchsafe / MIME 判定的**纯函数 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 大端 32 位 */
uint32_t mm_be32(const uint8_t *p);
/* 大端 24 位（FLAC 块长度） */
uint32_t mm_be24(const uint8_t *p);
/* ID3v2 的 7-bit synchsafe 长度 */
uint32_t mm_synchsafe32(const uint8_t *p);
/* 小端 16 位（WAV 用） */
uint32_t mm_le16(const uint8_t *p);
/* 小端 32 位（WAV 用） */
uint32_t mm_le32(const uint8_t *p);

/* 只看 image/png 前缀（大小写不敏感）——仅用于日志/回退提示：
 * 解码一律按文件魔数分派（见 mm_image.cc），APIC 的 MIME 字段常常是错的。 */
bool mm_mime_is_png(const char *mime);

#ifdef __cplusplus
}
#endif
