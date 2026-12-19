/* 媒体标签、封面、歌词和音频参数探测。文件读取和解码放在工作任务。 */
#include "media_meta.h"

#include "internal/mm_container.h"
#include "internal/mm_cover.h"
#include "internal/mm_image.h"      /* mm_photo_file_rgb565（图库的大图解码） */
#include "internal/mm_lrc.h"
#include "internal/mm_lyrics_file.h"

/* 歌词 */

void media_meta_lrc_reset(lrc_t *lrc)
{
    mm_lrc_reset(lrc);
}

esp_err_t media_meta_lrc_load_sidecar(const char *audio_path, lrc_t *out)
{
    return mm_lrc_load_sidecar(audio_path, out);
}

esp_err_t media_meta_lrc_parse(const char *text, lrc_t *out)
{
    return mm_lrc_parse(text, out);
}

esp_err_t media_meta_lyrics_load_file(const char *lrc_path, lrc_t *out)
{
    return mm_lyrics_load_file(lrc_path, out);
}

esp_err_t media_meta_lyrics_load(const char *audio_path, lrc_t *out)
{
    return mm_lyrics_load(audio_path, out);
}

esp_err_t media_meta_embedded_lyrics(const char *audio_path, char **text)
{
    return mm_embedded_lyrics(audio_path, text);
}

void media_meta_lyrics_free(char *text)
{
    mm_lyrics_free(text);
}

int media_meta_lrc_index_at(const lrc_t *lrc, uint32_t pos_ms)
{
    return mm_lrc_index_at(lrc, pos_ms);
}

/* 内嵌封面 */

esp_err_t media_meta_cover_rgb565(const char *audio_path, int max_dim,
                                  uint8_t **pixels, int *out_w, int *out_h)
{
    return mm_cover_from_audio(audio_path, max_dim, pixels, out_w, out_h);
}

/* 必须用 jpeg_free_align 释放（像素是 jpeg_calloc_align 分配的，见 mm_image.cc） */
void media_meta_cover_free(uint8_t *pixels)
{
    mm_cover_free(pixels);
}

esp_err_t media_meta_image_file_rgb565(const char *img_path, int max_dim,
                                       uint8_t **pixels, int *out_w, int *out_h)
{
    return mm_cover_from_file(img_path, max_dim, pixels, out_w, out_h);
}

esp_err_t media_meta_image_mem_rgb565(const uint8_t *data, size_t len, int max_dim,
                                      uint8_t **pixels, int *out_w, int *out_h)
{
    return mm_cover_from_mem(data, len, max_dim, pixels, out_w, out_h);
}

/* 大图（图库）：JPEG 走解码期 scale，别整解再降采样 —— 见 mm_image.cc 的说明 */
esp_err_t media_meta_photo_file_rgb565(const char *img_path, int max_dim,
                                       uint8_t **pixels, int *out_w, int *out_h)
{
    return mm_photo_file_rgb565(img_path, max_dim, pixels, out_w, out_h);
}

/* 音频参数探测 */

size_t media_meta_audio_data_offset(const char *audio_path)
{
    return mm_audio_data_offset(audio_path);
}

esp_err_t media_meta_probe_mp3(const char *audio_path, audio_probe_t *out)
{
    return mm_probe_mp3(audio_path, out);
}

/* 本地曲目的时长/码率主来源（audio_service 在 MUSIC_INFO 里调），行为不能变 */
esp_err_t media_meta_probe_audio(const char *audio_path, audio_probe_t *out)
{
    return mm_probe_audio(audio_path, out);
}
