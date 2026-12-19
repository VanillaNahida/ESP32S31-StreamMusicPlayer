/* 在线封面和歌词缓存。 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "online_service.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 封面字节上限。解码端 media_meta 的 MEDIA_META_COVER_FILE_MAX 必须 ≥ 这个值，
 * 否则会出现"下下来了却解不了"。两个都放在 4 MB：
 * 封面正常只有 100~300 KB，但平台的原图可能大得离谱（实测某首网易云封面
 * 原图 7.6 MB），所以下面还挂了 ?param= 让服务端先缩图，这个上限只当兜底。 */
#define COVER_MAX_BYTES    (4u * 1024u * 1024u)

/* 请求网易云 CDN 缩略图，避免大封面超出下载和解码预算。 */
#define ONLINE_COVER_PARAM  300

/* ---- PSRAM 封面/歌词缓存（不落 SD，见 online_service.h 文件头） ---- */
#define COVER_CACHE_MAX       8
#define COVER_CACHE_BYTES_MAX (4u * 1024u * 1024u)
#define LRC_CACHE_MAX         8
#define LRC_CACHE_BYTES_MAX   (256u * 1024u)

/* 清掉 PSRAM 里的封面/歌词缓存（online_cache_clear / logout 用） */
void os_media_cache_clear(void);

/*
 * 封面格式：只认文件头魔数，绝不看 URL 后缀或 Content-Type。
 *
 * 平台这两个都会撒谎（2026-10 实测网易云）：
 *     URL 后缀 .jpg、Content-Type: image/jpg，实际字节是 PNG。
 *   解码端 media_meta 的 image_to_rgb565() 同样是按魔数分派的（PNG 走 libpng、
 *   其余按 JPEG 走 esp_new_jpeg），所以这里判定一致，不会出现"按后缀选了错的解码器"。
 *
 * 返回可打印的格式名；不认识的（WebP / GIF / HTML 错误页…）返回 NULL 并给出名字。
 */
const char *os_cover_format(const uint8_t *d, size_t n, const char **why);

#ifdef __cplusplus
}
#endif
