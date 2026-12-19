/* 从 PCM 缓冲取样，按需转换后编码并发送 SBC 帧。 */

#include "bts_feed.h"

#include <string.h>

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/stream_buffer.h"

#include "bts_audio.h"
#include "bts_state.h"

static const char *TAG = "bt_svc";   /* 与拆分前一致：日志里仍显示 bt_svc */

/* PCM 环形缓冲（存 PSRAM，≈340 ms @48k/16b/2ch） */
StreamBufferHandle_t bts_pcm;
static TaskHandle_t  s_feed_task;

/* SBC 和所需的重采样器就绪后才允许消费 PCM。 */
static volatile bool s_feed_ready;

/* 馈送路径诊断计数（2026-10 加）：用来判断"发不够"到底卡在哪一段 */
static volatile uint32_t s_acq_retry;      /* acquire_write 拿不到缓冲的次数 */
static volatile uint32_t s_acq_sleep_ms;   /* 为此睡掉的总毫秒 */
static volatile uint32_t s_rel_timeout;    /* release_write 超时（丢帧）次数 */
static volatile uint64_t s_enc_us;         /* SBC 编码累计耗时（us） */
static volatile uint32_t s_feed_idle;      /* feed_task 因"没数据"空转的次数 */

static uint32_t s_tx_frames;     /* 已发出的编码帧数（统计） */
static uint32_t s_tx_bytes;      /* 已发出的编码字节数（统计） */
static uint32_t s_asrc_err_logged;/* ASRC 失败计数（限频打日志用） */
static uint32_t s_asrc_probe;     /* 前几次 ASRC 转换的"进/出"探测日志 */
static int64_t  s_tx_t0;          /* 吞吐统计窗口起点（us） */
static uint32_t s_last_drop_log_ms;/* 环形缓冲满的上次告警时刻 */

/* 协议栈控制发送节拍，应用按媒体时钟限制提前量。 */
static uint32_t s_media_fps;        /* 对端帧率（帧/秒，仅用于日志/预算）；0 = 未知/不限制 */
/*
 * 帧率用千分位定点存：44100/128 = 344.53，整数存成 344 会慢 0.15%
 * （每分钟差 0.09 秒，长期会把对端缓冲抽干 → 偶尔咔哒）。
 */
static uint32_t s_media_fps_x1000;  /* 帧率 × 1000（344531 = 344.531 f/s）*/
static int64_t  s_pace_us;          /* 媒体时钟起点（esp_timer，µs）；0 = 还没建立 */
static uint32_t s_pace_frames;      /* 媒体时钟建立以来已发出的帧数 */

/** 编码器刚就绪时调一次：按协商结果算对端帧率，并把媒体时钟归零 */
static void bts_pace_init(void)
{
    const uint32_t per_frame = (uint32_t)(bts_enc_in_bytes /
                                (bts_channels > 0 ? bts_channels * 2 : 2));
    s_media_fps_x1000 = (per_frame && bts_rate > 0)
                            ? (uint32_t)((uint64_t)bts_rate * 1000u / per_frame) : 0;
    s_media_fps       = s_media_fps_x1000 / 1000u;      /* 只给日志/预算用 */
    s_pace_us         = 0;
    s_pace_frames     = 0;
    if (s_media_fps_x1000) {
        ESP_LOGI(TAG, "media clock: %u.%03u f/s (每 %u us 一帧)",
                 (unsigned)(s_media_fps_x1000 / 1000u), (unsigned)(s_media_fps_x1000 % 1000u),
                 (unsigned)(1000000000ull / s_media_fps_x1000));
    }
}

/** 取一个"发送额度"：还没跑到此刻应该发的帧数就放行，跑在前面则 false（调用方睡 1 ms） */
static bool bts_pace_take(void)
{
    if (s_media_fps == 0) {
        return true;                     /* 帧率未知：不限制 */
    }
    if (s_pace_us == 0) {
        s_pace_us = esp_timer_get_time();/* 第一帧：只对表，不放行额外额度 */
        return true;
    }
    /* 应该发的帧数 = 经过时间(µs) × 帧率(×1000) ÷ 1e9；累计比较 → 不丢额度 */
    const int64_t  elapsed = esp_timer_get_time() - s_pace_us;
    const uint32_t should  = (uint32_t)((uint64_t)elapsed * (uint64_t)s_media_fps_x1000 /
                                        1000000000ull);
    return s_pace_frames < should;
}

/* 编码暂存区里的一帧并交给 A2DP 源（一包 = 一个编码帧） */
static void bts_send_one_frame(esp_bt_audio_stream_handle_t h)
{
    esp_audio_enc_in_frame_t in = {};
    in.buffer = bts_stage;
    in.len    = (uint32_t)bts_enc_in_bytes;
    esp_audio_enc_out_frame_t out = {};
    out.buffer = bts_enc_frame;
    out.len    = (uint32_t)bts_enc_out_bytes;

    const int64_t t_enc0 = esp_timer_get_time();
    if (esp_audio_enc_process(bts_enc, &in, &out) != ESP_AUDIO_ERR_OK || out.encoded_bytes == 0) {
        bts_dropped = bts_dropped + (uint32_t)bts_enc_in_bytes;
    } else {
        s_enc_us = s_enc_us + (uint64_t)(esp_timer_get_time() - t_enc0);
        /* 发送池耗尽时短暂重试，队列超时则丢弃当前帧。 */
        for (int retry = 0; retry < 20; retry++) {
            esp_bt_audio_stream_packet_t pkt = {};
            if (esp_bt_audio_stream_acquire_write(h, &pkt, out.encoded_bytes) != ESP_OK || !pkt.data) {
                s_acq_retry = s_acq_retry + 1;
                s_acq_sleep_ms = s_acq_sleep_ms + 2;
                vTaskDelay(pdMS_TO_TICKS(2));
                continue;
            }
            memcpy(pkt.data, bts_enc_frame, out.encoded_bytes);
            pkt.size = out.encoded_bytes;
            if (esp_bt_audio_stream_release_write(h, &pkt, TX_WAIT_MS) != ESP_OK) {
                bts_dropped = bts_dropped + out.encoded_bytes;
                s_rel_timeout = s_rel_timeout + 1;
            } else {
                s_tx_frames++;
                s_pace_frames++;      /* 媒体时钟口径：真正发出去的帧数 */
                s_tx_bytes += out.encoded_bytes;
                if (s_tx_frames == 1) {
                    /* 第一帧：一线"通了"的最短判据（排查没声音时先看这一行） */
                    ESP_LOGI(TAG, "first a2dp frame sent (%u B)", (unsigned)out.encoded_bytes);
                }
                if ((s_tx_frames % FEED_LOG_EVERY_FRAMES) == 0) {
                    /* 带上时间窗口算实际帧率：A2DP 每秒必须发够 rate/128 帧，
                     * 少了就是"慢放"（对端欠载），多了会被丢（对端过载/噪音） */
                    const int64_t now = esp_timer_get_time();
                    const uint32_t per_frame = (uint32_t)(bts_enc_in_bytes /
                                              (bts_channels > 0 ? bts_channels * 2 : 2));
                    const double secs = (s_tx_t0 && now > s_tx_t0) ? (double)(now - s_tx_t0) / 1e6 : 0.0;
                    if (secs > 0.0) {
                        const uint32_t ring = (uint32_t)xStreamBufferBytesAvailable(bts_pcm);
                        ESP_LOGI(TAG, "a2dp tx: %u frames, %.0f f/s (need %.0f f/s), dropped %u B | "
                                 "acq_retry %u (%u ms slept), rel_to %u, enc %u us/frame, idle %u, ring %u B",
                                 (unsigned)s_tx_frames,
                                 (double)FEED_LOG_EVERY_FRAMES / secs,
                                 (double)bts_rate / (double)(per_frame ? per_frame : 1),
                                 (unsigned)bts_dropped,
                                 (unsigned)s_acq_retry, (unsigned)s_acq_sleep_ms,
                                 (unsigned)s_rel_timeout,
                                 (unsigned)(s_enc_us / (FEED_LOG_EVERY_FRAMES ? FEED_LOG_EVERY_FRAMES : 1)),
                                 (unsigned)s_feed_idle, (unsigned)ring);
                        s_acq_retry    = 0;
                        s_acq_sleep_ms = 0;
                        s_rel_timeout  = 0;
                        s_enc_us       = 0;
                        s_feed_idle    = 0;
                    } else {
                        ESP_LOGI(TAG, "a2dp tx: %u frames, dropped %u B",
                                 (unsigned)s_tx_frames, (unsigned)bts_dropped);
                    }
                    s_tx_t0 = now;
                }
            }
            break;
        }
    }

    /* 用掉一个编码帧的输入，把余量搬到前面 */
    if (bts_stage_len > (uint32_t)bts_enc_in_bytes) {
        const uint32_t rest = bts_stage_len - (uint32_t)bts_enc_in_bytes;
        memmove(bts_stage, bts_stage + bts_enc_in_bytes, rest);
        bts_stage_len = rest;
    } else {
        bts_stage_len = 0;
    }
}

static void feed_task(void *arg)
{
    (void)arg;
    for (;;) {
        esp_bt_audio_stream_handle_t h = bts_stream;
        if (!h || !bts_streaming || !bts_pcm) {
            /* 流没起来 / 已停：把编码器/重采样器收掉，等下次 STARTED 重建 */
            if (bts_enc) {
                bts_audio_close();
            }
            s_media_fps  = 0;            /* 编码器没了：节拍状态一并作废 */
            s_feed_ready = false;        /* 也不再接 PCM（见上面的说明）*/
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (!bts_enc && !bts_enc_open(h)) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        if (!s_feed_ready) {
            bts_pace_init();             /* 编码器刚就绪（或刚重建）：算对端帧率 */
            s_feed_ready = true;         /* 编码器 + ASRC 都好了，可以开始接 PCM */
        }

        /* 暂存里够一个编码帧就先编码发送 —— 但要过媒体时钟的限速（见 bts_pace_take）：
         * 协议栈对上游不回压，不限速就会全速发送（真机实测 3.8 倍实时）。 */
        if (bts_stage_len >= (uint32_t)bts_enc_in_bytes) {
            if (!bts_pace_take()) {
                vTaskDelay(1);           /* 额度用完：让出 1 ms（FREERTOS_HZ=1000） */
                continue;
            }
            bts_send_one_frame(h);
            continue;
        }

        /* 不需要重采样（对端就是 48 kHz）：直接按编码帧长度取 PCM。
         * 用带超时的阻塞取而不是"看一眼不够就睡 5 ms"：后者等于给馈送速率设了
         *   一个地板（每次最多 512 B / 5 ms ≈ 100 KB/s < 需要的 192 KB/s），
         *   缓冲一旦被抽空就再也追不上 —— 听感就是持续的"一卡一卡"。
         *   阻塞取在有数据时立刻返回，没数据才等（最多 5 ms）。 */
        if (!bts_asrc) {
            const size_t got = xStreamBufferReceive(bts_pcm, bts_stage + bts_stage_len,
                                                    (size_t)bts_enc_in_bytes, pdMS_TO_TICKS(5));
            if (got == 0) {
                s_feed_idle = s_feed_idle + 1;
                continue;
            }
            bts_stage_len += (uint32_t)got;
            continue;
        }

        /* 需要重采样：先取一段 48 kHz PCM，转成对端采样率再进暂存区。
         * ASRC 要的是整段，取不满就白取，所以这里只能"够不够"再取；
         * 但等待改成 1 ms（原来 5 ms 同样是个速率地板）。 */
        if (xStreamBufferBytesAvailable(bts_pcm) < (size_t)bts_asrc_in_bytes) {
            s_feed_idle = s_feed_idle + 1;
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }
        if (xStreamBufferReceive(bts_pcm, bts_asrc_in, bts_asrc_in_bytes, 0) != bts_asrc_in_bytes) {
            continue;
        }
        uint32_t in_samples  = bts_asrc_in_bytes / bts_asrc_in_smp;
        uint32_t out_samples = bts_asrc_out_cap_samples;
        if (esp_asrc_process(bts_asrc, bts_asrc_in, in_samples, bts_asrc_out, &out_samples) !=
                ESP_ASRC_ERR_OK || out_samples == 0) {
            bts_dropped = bts_dropped + bts_asrc_in_bytes;
            /* 别静默失败：重采样挂了等于又回到"没声音"，必须能看见 */
            if ((++s_asrc_err_logged % 200) == 1) {
                ESP_LOGW(TAG, "asrc process failed (%u in-samples, first at #%u)",
                         (unsigned)in_samples, (unsigned)s_asrc_err_logged);
            }
            continue;
        }
        /* 前几次把"进多少、出多少"打出来：48k→44.1k 应该是 128 进 ≈ 117~118 出。
         * 这个比例不对（比如出=进，或者出=0）就是重采样没生效，声音必然不对。 */
        if (s_asrc_probe < 5) {
            s_asrc_probe++;
            ESP_LOGI(TAG, "asrc probe #%u: %u in -> %u out frames",
                     (unsigned)s_asrc_probe, (unsigned)in_samples, (unsigned)out_samples);
        }
        bts_stage_append(bts_asrc_out, out_samples * bts_asrc_out_smp);
    }
}

/* init 用：建 PCM 缓冲（PSRAM 优先）+ feed 任务（幂等） */
esp_err_t bts_feed_start(void)
{
    if (!bts_pcm) {
        bts_pcm = xStreamBufferCreateWithCaps(PCM_BUF_BYTES, PCM_BUF_TRIGGER, MALLOC_CAP_SPIRAM);
        if (!bts_pcm) {
            ESP_LOGW(TAG, "PSRAM stream buffer failed, fall back to internal");
            bts_pcm = xStreamBufferCreate(PCM_BUF_BYTES, PCM_BUF_TRIGGER);
        }
        if (!bts_pcm) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (!s_feed_task) {
        /* 将蓝牙转换和 SBC 编码放在核 0，避免与核 1 的音频输出争用 CPU。 */
        xTaskCreatePinnedToCore(feed_task, "bt_feed", FEED_TASK_STACK, NULL, 6,
                                &s_feed_task, 0);
    }
    return ESP_OK;
}

/* deinit 用：先删任务（此时它可能正在编码/发送），再删环形缓冲 */
void bts_feed_stop(void)
{
    if (s_feed_task) {
        vTaskDelete(s_feed_task);
        s_feed_task = NULL;
    }
    if (bts_pcm) {
        vStreamBufferDelete(bts_pcm);
        bts_pcm = NULL;
    }
}

bool bts_feed_created(void)
{
    return bts_pcm != NULL || s_feed_task != NULL;
}

esp_err_t bt_service_write_pcm(const uint8_t *data, size_t len)
{
    if (!data || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    /*
     * 一帧 PCM 的字节数（48k/2ch/16bit = 4）。写进缓冲的字节数必须是它的整数倍，
     * 原因见下面那段长注释。
     */
    const size_t frame = A2DP_PCM_FRAME_BYTES;
    len -= len % frame;                     /* 调用方本来就按帧给；半帧不处理 */
    if (len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    /* 这段 PCM 在 48k/2ch/16bit 下代表多少毫秒（用于没处可写时"按时间睡"） */
    const uint32_t dur_ms = (uint32_t)(((uint64_t)len * 1000ULL) /
                                       ((uint64_t)A2DP_PCM_RATE * A2DP_PCM_CH * (A2DP_PCM_BITS / 8)));

    if (!bts_pcm || !bts_streaming || !s_feed_ready) {
        /* 发送端未就绪时按音频时长等待，避免解码端空转。 */
        vTaskDelay(pdMS_TO_TICKS(dur_ms > 0 ? dur_ms : 1));
        return ESP_ERR_INVALID_STATE;
    }

    /* 按完整 PCM 帧写入，防止短写打乱声道。缓冲满时限时等待，给解码端施加背压。 */
    const int64_t t_start  = esp_timer_get_time();
    const int64_t budget_us = 200 * 1000;
    size_t off = 0;
    while (off < len) {
        const int64_t spent = esp_timer_get_time() - t_start;
        if (spent >= budget_us) {
            break;                          /* 200 ms 用完：剩下的整帧丢掉 */
        }
        size_t space = xStreamBufferSpacesAvailable(bts_pcm);
        size_t fit   = space - (space % frame);
        if (fit == 0) {
            /*
             * 一帧都塞不下：阻塞等一帧的位置。只请求 1 帧 → 成功就是整帧、超时就是
             * 0 字节，绝不会写进半帧（这正是上面【一】要避免的）。
             */
            fit = frame;
        }
        size_t want = len - off;
        if (want > fit) {
            want = fit;                     /* fit 恒为帧长整数倍（或正好 1 帧） */
        }
        const uint32_t wait_ms = (uint32_t)((budget_us - spent) / 1000);
        const size_t got = xStreamBufferSend(bts_pcm, data + off, want,
                                             pdMS_TO_TICKS(wait_ms > 0 ? wait_ms : 1));
        off += got;
        if (got < want) {
            break;                          /* 没等到位置 */
        }
    }

    if (off != len) {
        bts_dropped = bts_dropped + (uint32_t)(len - off);
        const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
        if (now_ms - s_last_drop_log_ms > 2000) {
            s_last_drop_log_ms = now_ms;
            ESP_LOGW(TAG, "pcm ring full after 200ms: dropped %u B (total %u B, 已按帧对齐)",
                     (unsigned)(len - off), (unsigned)bts_dropped);
        }
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

uint32_t bt_service_dropped_bytes(void) { return bts_dropped; }
