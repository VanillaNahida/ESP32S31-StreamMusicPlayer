/* 本地文件由解码器定位，在线流按字节偏移重连。 */
#include "audio_internal.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "espaudiocore.h"

static const char *TAG = "audio_seek";

/** 在线定位可用性：这类容器的解码器能从流中间靠同步字接上 */
static bool fmt_stream_seekable(int fmt)
{
    return fmt == ESPAUDIOCORE_FMT_MP3 || fmt == ESPAUDIOCORE_FMT_AAC;
}

bool audio_seek_supported(void)
{
    if (!audio_engine_session_active()) {
        return false;
    }
    if (!audio_engine_is_stream()) {
        return true;                     /* 本地文件：库内 seek，恒可用 */
    }
    if (!fmt_stream_seekable(audio_http_format())) {
        return false;
    }
    /* 在线要能算"时间 → 字节"：总字节（Content-Length）× 时长（上层告知） */
    return audio_engine_bitrate() != 0;
}

/** 本地：库内 seek + 丢掉 seek 前的残留 PCM + 重置时间轴基准 */
static esp_err_t seek_local(uint32_t pos_ms)
{
    const esp_err_t err = audio_engine_seek_ms((int64_t)pos_ms);
    if (err == ESP_OK) {
        /* seek 请求与真正生效之间，ringbuf 里还留着"旧位置"的 PCM；
         * 不丢掉的话听感是"先播一小段旧声音再跳到新位置" */
        audio_output_flush();
        audio_output_note_seek(pos_ms);
        ESP_LOGI(TAG, "local seek -> %u ms", (unsigned)pos_ms);
    } else {
        ESP_LOGW(TAG, "local seek %u ms failed: %s", (unsigned)pos_ms, esp_err_to_name(err));
    }
    return err;
}

/** 在线：停会话 → Range 重开 → 重开解码会话 */
static esp_err_t seek_stream(uint32_t pos_ms)
{
    const uint32_t bps = audio_engine_bitrate();
    if (!bps) {
        return ESP_ERR_NOT_SUPPORTED;    /* 算不出码率就没有字节位置可用 */
    }
    const uint64_t byte = (uint64_t)pos_ms * bps / 8000ull;
    ESP_LOGI(TAG, "stream seek -> %u ms = byte %llu (%u bps)", (unsigned)pos_ms,
             (unsigned long long)byte, (unsigned)bps);

    /*
     * 拖动前的播放位置：重开失败时要回到这里。
     * 为什么必须回退：拖动会先把旧会话整个停掉，如果新会话起不来又不补救，
     * 用户看到的就是"拖了一下 → 歌没了、彻底安静"（比"拖不动"糟糕得多）。
     * 回退点用"送去硬件的字节 ÷ 192"算出来，就是耳朵刚才听到的位置。
     */
    const uint32_t back_ms = audio_output_position_ms();

    audio_core_lock();

    audio_engine_stop();                 /* 先彻底停掉旧会话（含输出任务收尾） */
    esp_err_t err = audio_http_start(byte);
    if (err == ESP_OK && !audio_http_wait_ready(8000)) {
        err = ESP_ERR_TIMEOUT;
    }
    if (err == ESP_OK) {
        err = audio_engine_start_stream(audio_http_format());
    }

    if (err != ESP_OK) {
        ESP_LOGW(TAG, "stream seek failed: %s -> 回退到拖动前的 %u ms",
                 esp_err_to_name(err), (unsigned)back_ms);
        /* 尽力把播放接回原位：目标位置 -> 拖动前的位置 -> 从头 */
        const int fmt = audio_http_format();
        const uint64_t back_byte = (uint64_t)back_ms * bps / 8000ull;
        esp_err_t e2 = audio_http_start(back_byte);
        if (e2 == ESP_OK && !audio_http_wait_ready(8000)) {
            e2 = ESP_ERR_TIMEOUT;
        }
        if (e2 == ESP_OK) {
            e2 = audio_engine_start_stream(fmt);
        }
        if (e2 == ESP_OK) {
            audio_output_flush();
            audio_output_note_seek(back_ms);     /* 时间轴也回到拖动前，界面不会停在假进度上 */
        } else {
            ESP_LOGE(TAG, "stream seek rollback failed too: %s", esp_err_to_name(e2));
            audio_http_stop();
        }
        audio_core_unlock();
        return err;                              /* 仍然如实告诉上层：这次拖动没成功 */
    }

    audio_core_unlock();

    audio_output_flush();
    audio_output_note_seek(pos_ms);
    return ESP_OK;
}

esp_err_t audio_seek_to(uint32_t pos_ms)
{
    if (!audio_engine_session_active()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!audio_engine_is_stream()) {
        /* 定位时持会话锁，防止切歌释放解码器。 */
        audio_core_lock();
        const esp_err_t err = seek_local(pos_ms);
        audio_core_unlock();
        return err;
    }
    return seek_stream(pos_ms);
}

bool audio_seek_landing_ms(uint32_t *out_ms)
{
    (void)out_ms;
    return false;    /* 见文件头"落点核对不再需要" */
}
