/* 输出任务把环形缓冲中的 PCM 转为 48 kHz 双声道 16 bit，按 192 B/ms 计时。板载 TDM 由 codec 驱动写入。 */
#include "audio_internal.h"

#include <string.h>

#include "esp_asrc.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/ringbuf.h"
#include "freertos/task.h"

#include "bsp.h"
#include "bt_service.h"
#include "espaudiocore.h"
#include "usb_audio_service.h"   /* USB 声卡（UAC 1.0）输出 */

static const char *TAG = "audio_out";

/* 软件分片限制单次处理延迟。硬件分片还要按输入和输出 DMA 长度缩小。 */
#define ASRC_SW_FRAMES    512
#define ASRC_HW_FRAMES    1024
/* GDMA 单描述符上限为 4080 B。输入和输出都限制在一段内，避免短块挂载多余数据。 */
#define ASRC_DMA_BLOCK_MAX  4080

/** 硬件 ASRC 单次处理超时。 */
#define ASRC_TIMEOUT_MS   200

/* 初始策略由 Kconfig 选择。打开失败时下方仍会尝试软件路径。 */
#if defined(CONFIG_AUDIO_OUT_ASRC_PERF_HW_ONLY)
#define ASRC_PERF_DEFAULT  ESP_ASRC_PERF_TYPE_HW_ONLY
#elif defined(CONFIG_AUDIO_OUT_ASRC_PERF_SW_SPEED)
#define ASRC_PERF_DEFAULT  ESP_ASRC_PERF_TYPE_SW_SPEED
#else
#define ASRC_PERF_DEFAULT  ESP_ASRC_PERF_TYPE_AUTO
#endif
/** 健康度日志窗口 */
#define STATS_WINDOW_MS   5000
/** 输出任务栈（只做 memcpy/重采样/写 codec，不要大） */
#define OUT_TASK_STACK    4096
#define OUT_TASK_PRIO     6
#define OUT_TASK_CORE     1     /* 与解码任务（core 0）分开，避免互相饿死 */

/* 状态 */

static RingbufHandle_t s_pcm_rb;
static TaskHandle_t    s_task;

static volatile uint32_t s_gen;          /**< 0 = 没有会话 */
static volatile bool     s_eos;          /**< 解码侧已到末尾，等输出抽干 */
static volatile bool     s_flowing;      /**< 本会话已消费 PCM，含静音路由 */
static volatile uint64_t s_played_bytes; /**< 送去硬件的 48k/16/2 字节数（时间轴） */
static volatile uint32_t s_tl_base_ms;   /**< 时间轴基准（换曲 0；seek 后 = 目标时刻） */
static volatile audio_out_t s_route = AUDIO_OUT_SPEAKER;
static volatile int      s_volume = 55;

/*
 * 可视化用的 PCM 监视回调（见 audio_service_set_pcm_monitor 的注释）。
 * 只在写硬件之后被调用，跑在输出任务上下文 —— 回调必须立刻返回。
 * s_pcm_cb 后写、s_pcm_user 先写：换订阅方时不会出现"新 user 配旧 cb"的组合。
 */
static audio_service_pcm_cb_t s_pcm_cb;
static void                  *s_pcm_user;

/* 重采样 */
static esp_asrc_handle_t s_asrc;
static uint32_t          s_src_rate;
static uint8_t           s_src_ch;
static uint8_t           s_src_bits;   /**< 解码源位深（24 表示源是 24-bit，ringbuf 仍是 16-bit） */
static uint16_t          s_in_smp_bytes;   /**< 源：每帧字节数（ch×2） */
static uint16_t          s_out_smp_bytes;  /**< 目标：每帧字节数（恒 4） */
static uint8_t          *s_in_buf;
static size_t            s_in_cap;         /**< ASRC 输入缓冲容量（字节） */
static uint8_t          *s_out_buf;

/* 提前预留对齐的内部 DMA 池，避免启动无线服务后缺少连续空间。 */
/* 池容量须覆盖对齐后的输入和输出，低采样率上采样时输出可能更大。 */
#define ASRC_POOL_BYTES   (14 * 1024)
static uint8_t          *s_asrc_pool;
static size_t            s_asrc_pool_sz;
static bool              s_bufs_from_pool;   /* 这两个指针不能 free */
static uint32_t          s_out_frames_cap;
static uint32_t          s_chunk_frames;   /**< 一次喂给 ASRC 的输入帧数（软 512 / 硬 ≤1024，再按 4080 B 压） */
static bool              s_asrc_hw;        /**< 本会话的重采样是否真的在硬件上跑（只影响日志/诊断） */
static uint32_t          s_asrc_err;       /**< esp_asrc_process 失败次数 */

/* 按会话累计帧数。96 → 48 kHz 时输出与输入之比应接近 0.5。 */
static uint32_t          s_asrc_in_frames;
static uint32_t          s_asrc_out_frames;
static uint32_t          s_asrc_calls;
static uint32_t          s_asrc_sat;       /**< 输出缓冲被写满（样本被截断）的次数 */
/** 对照 CPU 周期和墙钟耗时，排查计算开销及等待。周期计数可能回绕。 */
static volatile uint64_t s_stats_asrc_cyc;
/** mono→stereo 的权重：esp_asrc 硬件路径要求显式给 {1,1} 才认这条路 */
static float             s_weight[2] = {1.0f, 1.0f};

/** 蓝牙路软件音量用的暂存（按需增长） */
static uint8_t          *s_bt_stage;
static size_t            s_bt_stage_cap;

/** 暂存区归输出任务所有，拆除会话时仍可能在写设备。 */
static uint8_t          *s_stage;
static size_t            s_stage_cap;

/* 健康度统计 */
static uint32_t s_stats_ms;
static uint64_t s_stats_bytes;
static uint64_t s_stats_codec_us;
static uint64_t s_stats_asrc_us;
static uint64_t s_stats_wait_us;
static uint32_t s_stats_calls;
static uint32_t s_stats_gap_max_ms;
static uint32_t s_stats_last_ms;
static uint32_t s_codec_err;             /**< 写 codec 失败次数（统计窗口内） */

/* 小工具 */

static void ring_drain(void)
{
    if (!s_pcm_rb) {
        return;
    }
    for (;;) {
        size_t got = 0;
        uint8_t *it = (uint8_t *)xRingbufferReceiveUpTo(s_pcm_rb, &got, 0, 4096);
        if (!it) {
            break;
        }
        vRingbufferReturnItem(s_pcm_rb, it);
    }
}

/** 16-bit PCM 就地软件音量缩放（带削波保护）。只给蓝牙路用：
 *  扬声器路的音量走 ES8389 的数字音量寄存器（更干净、也不占 CPU）。*/
static void pcm16_scale(uint8_t *buf, size_t samples, int percent)
{
    if (percent >= 100) {
        return;
    }
    if (percent < 0) {
        percent = 0;
    }
    int16_t *p = (int16_t *)buf;
    for (size_t i = 0; i < samples; i++) {
        int32_t v = ((int32_t)p[i] * percent) / 100;
        if (v > 32767) {
            v = 32767;
        } else if (v < -32768) {
            v = -32768;
        }
        p[i] = (int16_t)v;
    }
}

static uint8_t *bt_stage(size_t need)
{
    if (s_bt_stage_cap >= need) {
        return s_bt_stage;
    }
    uint8_t *p = (uint8_t *)heap_caps_malloc(need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) {
        p = (uint8_t *)heap_caps_malloc(need, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (!p) {
        return NULL;
    }
    if (s_bt_stage) {
        heap_caps_free(s_bt_stage);
    }
    s_bt_stage = p;
    s_bt_stage_cap = need;
    return s_bt_stage;
}

/** 重采样输出暂存，按需增长（只被 out_task 调用） */
static bool stage_ensure(size_t need)
{
    if (s_stage_cap >= need) {
        return s_stage != NULL;
    }
    uint8_t *p = (uint8_t *)heap_caps_malloc(need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) {
        p = (uint8_t *)heap_caps_malloc(need, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (!p) {
        ESP_LOGE(TAG, "stage alloc %u B failed", (unsigned)need);
        return false;
    }
    if (s_stage) {
        heap_caps_free(s_stage);
    }
    s_stage = p;
    s_stage_cap = need;
    return true;
}

/* 重采样（esp_asrc） */

static void asrc_close(void)
{
    if (s_asrc) {
        /* 对照关闭前后的日志，定位重复释放是否发生在 esp_asrc_close 内。 */
        ESP_LOGI(TAG, "asrc close: h=%p (src %u Hz %uch)", s_asrc,
                 (unsigned)s_src_rate, s_src_ch);
        esp_asrc_close(s_asrc);
        s_asrc = NULL;
        ESP_LOGI(TAG, "asrc closed");
    }
    if (s_in_buf) {
        if (!s_bufs_from_pool) {
            heap_caps_free(s_in_buf);
        }
        s_in_buf = NULL;          /* 池子里的那块留在 s_asrc_pool，下一首接着用 */
    }
    if (s_out_buf) {
        if (!s_bufs_from_pool) {
            heap_caps_free(s_out_buf);
        }
        s_out_buf = NULL;
    }
    s_bufs_from_pool = false;
    s_in_cap = 0;
    s_out_frames_cap = 0;
    s_chunk_frames = 0;
    s_asrc_hw = false;
    /* 清除上一会话的帧数和耗时。 */
    s_asrc_in_frames = 0;
    s_asrc_out_frames = 0;
    s_asrc_calls = 0;
}

/* 与 esp_asrc 的 S31 能力表同步，仅用于诊断。 */
static bool asrc_hw_rate_ok(uint32_t hz)
{
    return hz == 8000 || hz == 16000 || hz == 24000 || hz == 32000 ||
           hz == 44100 || hz == 48000;
}

/* 硬件缓冲须满足 DMA 和缓存行对齐要求。 */
static uint8_t *asrc_buf_alloc(size_t size, size_t align, const char *what, bool want_dma)
{
    if (align < 4) {
        align = 4;
    }
    if (!want_dma) {
        /* 软件转换优先使用 PSRAM，保留内部 DMA 空间供 SD 读取。 */
        return (uint8_t *)heap_caps_aligned_alloc(align, size,
                                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    uint8_t *p = (uint8_t *)heap_caps_aligned_alloc(
        align, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (!p) {
        ESP_LOGW(TAG, "%s: 内部 RAM 分配 %u B 失败，退回 PSRAM（含 cache 同步）",
                 what, (unsigned)size);
        p = (uint8_t *)heap_caps_aligned_alloc(
            align, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    return p;
}

/* 软件会话释放池后，下次硬件会话按需重建。 */
static bool asrc_pool_ensure(void)
{
    if (s_asrc_pool) {
        return true;
    }
    s_asrc_pool = (uint8_t *)heap_caps_aligned_alloc(
        64, ASRC_POOL_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (!s_asrc_pool) {
        ESP_LOGW(TAG, "asrc buffer pool 预留失败（%u B，DMA 堆紧张）—— 退回按需分配",
                 (unsigned)ASRC_POOL_BYTES);
        s_asrc_pool_sz = 0;
        return false;
    }
    s_asrc_pool_sz = ASRC_POOL_BYTES;
    ESP_LOGI(TAG, "asrc buffer pool: %u B @ %p (internal RAM, 64B aligned)",
             (unsigned)s_asrc_pool_sz, s_asrc_pool);
    return true;
}

static bool asrc_open(uint32_t src_rate, uint8_t src_ch)
{
    esp_asrc_cfg_t cfg = {};
    cfg.src_info.sample_rate     = src_rate;
    cfg.src_info.channel         = src_ch;
    cfg.src_info.bits_per_sample = AUDIO_OUT_BITS;
    cfg.dest_info.sample_rate    = AUDIO_OUT_RATE;
    cfg.dest_info.channel        = AUDIO_OUT_CHANNELS;
    cfg.dest_info.bits_per_sample = AUDIO_OUT_BITS;
    /* 打开失败时仍会尝试软件路径。 */
    cfg.perf_type = ASRC_PERF_DEFAULT;
    /* 软件转换的复杂度越高，单块耗时越长。 */
    cfg.complexity = 2;                    /* 只在软件路径生效（硬件忽略） */
    cfg.timeout_ms = ASRC_TIMEOUT_MS;      /* 只在硬件路径生效；0 是非法值 */
    if (src_ch != AUDIO_OUT_CHANNELS) {
        /* 单声道 → 立体声：显式给权重，硬件路径也认这种配置 */
        cfg.weight = s_weight;
        cfg.weight_len = 2;
        s_weight[0] = 1.0f;
        s_weight[1] = 1.0f;
    }

    /* 硬件不可用时尝试软件转换，避免按错误的时钟播放。 */
    esp_asrc_err_t orc = esp_asrc_open(&cfg, &s_asrc);
    if ((orc != ESP_ASRC_ERR_OK || !s_asrc) && cfg.perf_type != ESP_ASRC_PERF_TYPE_SW_SPEED) {
        ESP_LOGW(TAG, "asrc: 硬件路径开不起来 (%d, %u Hz %uch)，退回软件重采样",
                 (int)orc, (unsigned)src_rate, src_ch);
        cfg.perf_type = ESP_ASRC_PERF_TYPE_SW_SPEED;
        orc = esp_asrc_open(&cfg, &s_asrc);
    }
    if (orc != ESP_ASRC_ERR_OK || !s_asrc) {
        s_asrc = NULL;
        ESP_LOGE(TAG, "asrc open failed (%d): %u Hz %uch -> %d Hz %dch",
                 (int)orc, (unsigned)src_rate, src_ch, AUDIO_OUT_RATE, AUDIO_OUT_CHANNELS);
        return false;
    }
    if (esp_asrc_get_bytes_per_sample(s_asrc, &s_in_smp_bytes, &s_out_smp_bytes) != ESP_ASRC_ERR_OK ||
        s_in_smp_bytes == 0 || s_out_smp_bytes == 0) {
        asrc_close();
        return false;
    }

    /* 根据源格式和策略推断硬件路径，仅用于诊断。 */
    s_asrc_hw = (cfg.perf_type != ESP_ASRC_PERF_TYPE_SW_SPEED) &&
                (src_rate != AUDIO_OUT_RATE) && asrc_hw_rate_ok(src_rate) && src_ch <= 2;
    /* 输出还须给 RX DMA 留出 16 帧补偿空间。 */
    uint32_t chunk = s_asrc_hw ? ASRC_HW_FRAMES : ASRC_SW_FRAMES;
    if (s_asrc_hw) {
        uint32_t lim_in  = ASRC_DMA_BLOCK_MAX / s_in_smp_bytes;
        uint32_t lim_out = ASRC_DMA_BLOCK_MAX / s_out_smp_bytes;
        lim_out = (lim_out > 16) ? (lim_out - 16) : 1;
        const uint32_t by_out = (uint32_t)((uint64_t)lim_out * src_rate / AUDIO_OUT_RATE);
        const uint32_t lim = (lim_in < by_out) ? lim_in : by_out;
        if (chunk > lim) {
            chunk = lim;
        }
        chunk &= ~7u;               /* 取 8 帧整数倍，日志好读 */
        if (chunk < 8) {
            chunk = 8;              /* 兜底：极端比率下也不能是 0 */
        }
    }
    s_chunk_frames = chunk;

    uint32_t out_frames = 0;
    if (esp_asrc_get_out_sample_num(s_asrc, s_chunk_frames, &out_frames) != ESP_ASRC_ERR_OK ||
        out_frames == 0) {
        asrc_close();
        return false;
    }
    /* 以库返回的容量为准，避免自行估算改变软件转换器的分片行为。 */
    /* 在库给出的帧数上预留余量，覆盖 DMA 补偿并按缓存行对齐。 */
    size_t align = 64;
    esp_asrc_buffer_alignment_t al = {};
    if (esp_asrc_get_buffer_alignment(&al) == ESP_ASRC_ERR_OK && al.outbuf_addr_align >= 4) {
        align = al.outbuf_addr_align;
    }
    size_t cap_sz = ((size_t)out_frames + 64) * s_out_smp_bytes;
    cap_sz = (cap_sz + align - 1) & ~(align - 1);
    /* 容量按完整采样帧计算。 */
    for (int guard = 0; guard < 16 && (cap_sz % s_out_smp_bytes) != 0; guard++) {
        cap_sz += align;
    }
    s_out_frames_cap = (uint32_t)(cap_sz / s_out_smp_bytes);
    s_in_cap = (size_t)s_chunk_frames * s_in_smp_bytes;

    /* 输入区向上对齐，保证其后的输出区也对齐。 */
    const size_t in_al = (s_in_cap + align - 1) & ~(align - 1);
    /* 软件路径释放内部池。曾因 DMA 堆不足导致 SD 读取报 ESP_ERR_NO_MEM。 */
    if (!s_asrc_hw && s_asrc_pool) {
        ESP_LOGI(TAG, "asrc: 软件路径不需要 DMA，释放 %u B 内部池（还给 SD/蓝牙的 DMA 堆）",
                 (unsigned)s_asrc_pool_sz);
        heap_caps_free(s_asrc_pool);
        s_asrc_pool    = NULL;
        s_asrc_pool_sz = 0;
    }
    if (s_asrc_hw && asrc_pool_ensure() && (in_al + cap_sz) <= s_asrc_pool_sz) {
        s_in_buf        = s_asrc_pool;
        s_out_buf       = s_asrc_pool + in_al;
        s_bufs_from_pool = true;
    } else {
        s_bufs_from_pool = false;
        if (s_asrc_pool) {
            ESP_LOGW(TAG, "asrc pool %u B too small for in %u + out %u — fallback to heap",
                     (unsigned)s_asrc_pool_sz, (unsigned)in_al, (unsigned)cap_sz);
        }
        s_in_buf  = asrc_buf_alloc(s_in_cap, align, "asrc in", s_asrc_hw);
        s_out_buf = asrc_buf_alloc(cap_sz, align, "asrc out", s_asrc_hw);
    }
    if (!s_in_buf || !s_out_buf) {
        ESP_LOGE(TAG, "asrc buffer alloc failed (in %u B / out %u B)",
                 (unsigned)s_in_cap, (unsigned)cap_sz);
        asrc_close();
        return false;
    }

    /* 同时记录输入分片和输出容量，实际产出见帧数统计。 */
    ESP_LOGI(TAG, "asrc ready (%s): %u Hz %uch -> %d Hz %dch | in %u frames/call, "
                  "out cap %u frames | buf in %u B, out %u B, align %u, timeout %d ms",
             s_asrc_hw ? "hw" : "sw", (unsigned)src_rate, src_ch,
             AUDIO_OUT_RATE, AUDIO_OUT_CHANNELS,
             (unsigned)s_chunk_frames, (unsigned)s_out_frames_cap,
             (unsigned)s_in_cap, (unsigned)cap_sz, (unsigned)align, ASRC_TIMEOUT_MS);
    if (!s_asrc_hw) {
        /* 当前硬件能力表不含 96/192 kHz，高采样率落到软件路径时需关注处理耗时。 */
        ESP_LOGW(TAG, "asrc: %u Hz 走**软件**重采样（硬件只支持 16bit + "
                      "8/16/24/32/44.1/48 kHz）—— 高倍率（96k/192k 源）会明显卡顿",
                 (unsigned)src_rate);
    }
    return true;
}

/** 解码器异步上报格式，仅在采样率或声道变化时重建转换器。 */
static void pump_format(void)
{
    uint32_t rate = 0;
    uint8_t ch = 0, bits = 0;

    const esp_err_t ferr = espaudiocore_get_format(&rate, &ch, &bits);
    if (ferr != ESP_OK || rate == 0 || ch == 0) {
        return;
    }
    if (rate == s_src_rate && ch == s_src_ch) {
        return;
    }

    asrc_close();
    s_src_rate = rate;
    s_src_ch = ch;
    s_src_bits = bits;
    ESP_LOGI(TAG, "source format: %u Hz %uch (bits=%u; ringbuf 恒为 16-bit)", (unsigned)rate, ch, bits);

    if (rate == AUDIO_OUT_RATE && ch == AUDIO_OUT_CHANNELS) {
        return;     /* 直通，不需要重采样 */
    }
    asrc_open(rate, ch);
}

/* 写硬件 */

/* 设备写入可能阻塞，调用前释放会话锁。 */
static void write_out(const uint8_t *pcm, size_t bytes, audio_out_t route, int vol)
{
    const int64_t t0 = esp_timer_get_time();

    /* USB 写失败时同步切回板载输出，处理设备拔出。 */
    if (route == AUDIO_OUT_USB) {
        const esp_err_t uerr = usb_audio_write(pcm, bytes, 0);
        if (uerr == ESP_ERR_INVALID_STATE) {
            /* 设备真的没了：这一块就直接走板载，别留一段静音 */
            route = AUDIO_OUT_SPEAKER;
            audio_output_set_route(AUDIO_OUT_SPEAKER);
            ESP_LOGW(TAG, "usb device gone -> fall back to speaker");
        } else if (uerr != ESP_OK) {
            /* 环形缓冲满之类的软错误：丢这一块就好，路由不动（否则会莫名其妙跳回扬声器） */
            ESP_LOGD(TAG, "usb write soft error (%s), drop block", esp_err_to_name(uerr));
        }
    }

    if (route == AUDIO_OUT_SPEAKER) {
        esp_codec_dev_handle_t dev = bsp_audio_codec();
        if (dev && esp_codec_dev_write(dev, (void *)pcm, bytes) != ESP_OK) {
            s_codec_err++;
        }
    } else if (route == AUDIO_OUT_BLUETOOTH) {
        if (vol > 0) {
            /* AVRCP 绝对音量和软件增益只用一种，避免重复衰减。 */
            if (vol < 100 && !bt_service_volume_is_avrcp()) {
                uint8_t *dst = bt_stage(bytes);
                if (dst) {
                    memcpy(dst, pcm, bytes);
                    pcm16_scale(dst, bytes / 2, vol);
                    bt_service_write_pcm(dst, bytes);
                } else {
                    bt_service_write_pcm(pcm, bytes);
                }
            } else {
                bt_service_write_pcm(pcm, bytes);
            }
        }
        /* vol == 0：静音，不推数据，但时间轴照走（与 GMF 时代一致） */
    }
    /* AUDIO_OUT_NONE：只走时间轴 */

    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    s_played_bytes += bytes;
    /* 静音路由也要标记已消费 PCM，避免起播超时。 */
    s_flowing = true;

    s_stats_bytes += bytes;
    s_stats_calls++;
    s_stats_codec_us += (uint64_t)(esp_timer_get_time() - t0);
    if (s_stats_last_ms) {
        const uint32_t gap = now - s_stats_last_ms;
        if (gap > s_stats_gap_max_ms) {
            s_stats_gap_max_ms = gap;
        }
    }
    s_stats_last_ms = now;

    /* 更新进度和统计后再通知频谱订阅者。 */
    if (s_pcm_cb && bytes >= 4) {
        s_pcm_cb((const int16_t *)pcm, bytes / 4, s_pcm_user);
    }
}

/** 每五秒比较产出音频时长和实际耗时，结合转换、等待和最大间隔定位欠载。 */
static void stats_tick(void)
{
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    if (s_stats_ms == 0) {
        s_stats_ms = now;
        return;
    }
    const uint32_t win = now - s_stats_ms;
    if (win < STATS_WINDOW_MS) {
        return;
    }
    const uint32_t audio_ms = (uint32_t)(s_stats_bytes / AUDIO_OUT_BYTES_PER_MS);
    const uint32_t permille = win ? (uint32_t)((uint64_t)audio_ms * 1000ull / win) : 0;
    const uint32_t kbps = (uint32_t)((uint64_t)s_stats_bytes * 1000ull / win / 1024ull);
    const uint32_t ring_free = s_pcm_rb ? (uint32_t)xRingbufferGetCurFreeSize(s_pcm_rb) : 0;
    /* 按固定主频换算核心周期差，结果包含抢占时间。 */
    const uint32_t cpu_khz = (uint32_t)CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ * 1000u;
    const uint64_t asrc_cpu_ms = cpu_khz ? (s_stats_asrc_cyc / cpu_khz) : 0;
    /* 同时跟踪内部堆余量和最大连续块，排查 TLS 分配失败。 */
    const uint32_t mem_int    = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024u;
    const uint32_t mem_intmax = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024u;
    const uint32_t mem_dma    = heap_caps_get_free_size(MALLOC_CAP_DMA) / 1024u;
    /* SD 临时 DMA 缓冲至少需要 512 B 连续空间。 */
    const uint32_t mem_dmamax = heap_caps_get_largest_free_block(MALLOC_CAP_DMA) / 1024u;
    const uint32_t mem_psram  = heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024u;
    ESP_LOGI(TAG, "play stats: PCM %u KB/s | 产 %u ms / 墙 %u ms (%u.%u%%) | codec %llu ms, "
                  "asrc %llu ms (cpu %llu ms), wait %llu ms | gap max %u ms, calls %u, "
                  "ring free %u B, route %d, src %u Hz %uch/%ubit%s%s | mem int %u KB "
                  "(max %u) dma %u (max %u) psram %u KB",
             (unsigned)kbps, (unsigned)audio_ms, (unsigned)win,
             (unsigned)(permille / 10), (unsigned)(permille % 10),
             (unsigned long long)(s_stats_codec_us / 1000),
             (unsigned long long)(s_stats_asrc_us / 1000),
             (unsigned long long)asrc_cpu_ms,
             (unsigned long long)(s_stats_wait_us / 1000),
             (unsigned)s_stats_gap_max_ms, (unsigned)s_stats_calls, (unsigned)ring_free,
             (int)s_route, (unsigned)s_src_rate, s_src_ch, (unsigned)s_src_bits,
             s_asrc ? (s_asrc_hw ? " (asrc-hw)" : " (asrc-sw)") : "",
             s_codec_err ? " [codec write errors!]" : "",
             (unsigned)mem_int, (unsigned)mem_intmax, (unsigned)mem_dma,
             (unsigned)mem_dmamax, (unsigned)mem_psram);

    /* 硬件路径耗时过高时检查是否实际回退到软件。 */
    const uint64_t win_us = (uint64_t)win * 1000ull;
    if (s_asrc_hw && win_us && (s_stats_asrc_us * 100ull) > (win_us * 20ull)) {
        ESP_LOGW(TAG, "asrc: 标称硬件但本窗口重采样占 %llu%% 墙钟（应亚毫秒级）——"
                      "AUTO 很可能在 esp_asrc 内部退回了软件（硬件 stream 被占？）",
                 (unsigned long long)(s_stats_asrc_us * 100ull / win_us));
    }

    s_stats_ms = now;
    s_stats_bytes = 0;
    s_stats_codec_us = 0;
    s_stats_asrc_us = 0;
    s_stats_asrc_cyc = 0;
    s_stats_wait_us = 0;
    s_stats_calls = 0;
    s_stats_gap_max_ms = 0;
}

/* 输出任务 */

/** 锁内准备 PCM。直通数据保留到归还 ringbuf，转换结果由输出任务持有。 */
static const uint8_t *prepare_block(uint8_t *data, size_t bytes, size_t *out_bytes)
{
    const size_t frame_bytes = (size_t)(s_src_ch ? s_src_ch : AUDIO_OUT_CHANNELS) * 2;
    bytes -= bytes % frame_bytes;      /* 半帧不处理（正常不会出现） */
    if (bytes == 0) {
        return NULL;
    }

    if (s_asrc && s_out_buf) {
        /* 按查询输出容量时的输入帧数分片，避免缓冲不足导致转换器空转。 */
        const uint32_t chunk_max_bytes = (uint32_t)s_chunk_frames * (uint32_t)frame_bytes;
        size_t done     = 0;      /* 已处理的输入字节数 */
        size_t produced = 0;      /* 已写进 s_stage 的输出字节数 */

        while (done < bytes) {
            const size_t left  = bytes - done;
            const size_t chunk = (left > chunk_max_bytes) ? chunk_max_bytes : left;
            const uint32_t in_frames = (uint32_t)(chunk / frame_bytes);
            uint32_t out_frames = s_out_frames_cap;

            if (in_frames == 0 || !s_in_buf ||
                (size_t)in_frames * frame_bytes > s_in_cap) {
                break;
            }
            /* 先复制到对齐的私有输入区，避免直接把环形缓冲的任意偏移交给 DMA。 */
            memcpy(s_in_buf, data + done, (size_t)in_frames * frame_bytes);

            const int64_t  t0 = esp_timer_get_time();
            const uint32_t c0 = esp_cpu_get_cycle_count();
            const esp_asrc_err_t rc = esp_asrc_process(s_asrc, s_in_buf, in_frames,
                                                      s_out_buf, &out_frames);
            /* 记录处理期间的核心周期差，包含任务被抢占的时间。 */
            s_stats_asrc_cyc += (uint32_t)(esp_cpu_get_cycle_count() - c0);
            s_stats_asrc_us  += (uint64_t)(esp_timer_get_time() - t0);

            if (rc != ESP_ASRC_ERR_OK || out_frames == 0) {
                s_asrc_err = s_asrc_err + 1;  /* volatile 上不能用 ++（C++20 起 -Werror=volatile） */
                if ((s_asrc_err % 200) == 1) {
                    ESP_LOGW(TAG, "asrc process failed (%u in-frames, cap %u, #%u)",
                             (unsigned)in_frames, (unsigned)s_out_frames_cap,
                             (unsigned)s_asrc_err);
                }
                return NULL;      /* 转换失败时丢弃当前块，避免空转。 */
            }

            /* 输出达到容量上限时检查是否发生截断。 */
            if (out_frames >= s_out_frames_cap) {
                s_asrc_sat = s_asrc_sat + 1;
                if ((s_asrc_sat % 200) == 1) {
                    ESP_LOGW(TAG, "asrc output saturated (%u in-frames -> cap %u, #%u)："
                                  "本块样本被截断", (unsigned)in_frames,
                             (unsigned)s_out_frames_cap, (unsigned)s_asrc_sat);
                }
            }

            const size_t n = (size_t)out_frames * s_out_smp_bytes;
            if (!stage_ensure(produced + n)) {
                return NULL;
            }
            memcpy(s_stage + produced, s_out_buf, n);
            produced += n;

        /* 见 s_asrc_in_frames 的说明：每 ~900 次调用（≈5 秒）打一次采样率比 */
        s_asrc_in_frames += in_frames;
        s_asrc_out_frames += out_frames;
        s_asrc_calls++;
        if ((s_asrc_calls % 900u) == 0u) {
            const uint32_t permille = (uint32_t)((uint64_t)s_asrc_out_frames * 1000ull /
                                                (uint64_t)(s_asrc_in_frames ? s_asrc_in_frames : 1u));
            ESP_LOGI(TAG, "asrc ratio: %u calls, in %u frames -> out %u frames, "
                     "out/in = %u/1000（96k->48k 应为 500，44.1k->48k 应为 1088）",
                     (unsigned)s_asrc_calls, (unsigned)s_asrc_in_frames,
                     (unsigned)s_asrc_out_frames, (unsigned)permille);
        }
            done     += chunk;
        }

        *out_bytes = produced;
        return s_stage;
    }

    *out_bytes = bytes;
    return data;
}

/* 格式更新和转换须与会话拆除互斥，避免重复释放。写设备可能阻塞，放在锁外。 */
static void out_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "output task started on core %d", xPortGetCoreID());

    for (;;) {
        const uint32_t gen = s_gen;
        if (gen == 0) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        /* 暂停时不消费：缓冲里那点音频留着，恢复后接着播（见 audio_internal.h） */
        if (!audio_engine_flow_gate()) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        size_t want = s_in_cap ? s_in_cap : 4096;
        size_t got = 0;
        const int64_t tw = esp_timer_get_time();
        uint8_t *item = (uint8_t *)xRingbufferReceiveUpTo(s_pcm_rb, &got, pdMS_TO_TICKS(100), want);
        if (!item || got == 0) {
            /* 取不到数据：统计"等数据"的耗时（这一列大 = 解码端供不上，不是重采样的锅） */
            s_stats_wait_us += (uint64_t)(esp_timer_get_time() - tw);
            /* 如果是"解码已到末尾"，说明积压播完了 → 上报 FINISHED */
            if (s_eos && gen == s_gen) {
                s_eos = false;
                audio_engine_output_drained(gen);
            }
            stats_tick();
            continue;
        }
        s_stats_wait_us += (uint64_t)(esp_timer_get_time() - tw);

        const uint8_t *pcm = NULL;
        size_t pcm_bytes = 0;
        audio_out_t route = AUDIO_OUT_SPEAKER;
        int vol = 100;

        audio_core_lock();
        if (s_gen == gen && audio_engine_flow_gate()) {
            pump_format();
            /* 容器探测缺少时长时向解码器查询。 */
            audio_engine_poll_duration();
            pcm = prepare_block(item, got, &pcm_bytes);
            route = s_route;
            vol = s_volume;
        }
        audio_core_unlock();

        if (pcm && pcm_bytes) {
            write_out(pcm, pcm_bytes, route, vol);   /* ← 锁外：写几十毫秒也不拖 UI */
        }
        vRingbufferReturnItem(s_pcm_rb, item);
        stats_tick();
    }
}

/* 对外（组件内部）接口 */

esp_err_t audio_output_init(void)
{
    if (s_pcm_rb) {
        return ESP_OK;      /* 幂等 */
    }
    /* PCM 缓冲放 PSRAM：内部 RAM 要留给射频（见 main.cc 的 RADIO_MIN_INTERNAL 检查） */
    s_pcm_rb = xRingbufferCreateWithCaps(AUDIO_PCM_RING_BYTES, RINGBUF_TYPE_BYTEBUF,
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_pcm_rb) {
        ESP_LOGW(TAG, "PSRAM ringbuf failed, falling back to internal RAM");
        s_pcm_rb = xRingbufferCreate(AUDIO_PCM_RING_BYTES, RINGBUF_TYPE_BYTEBUF);
    }
    if (!s_pcm_rb) {
        ESP_LOGE(TAG, "PCM ringbuf create failed");
        return ESP_ERR_NO_MEM;
    }

    /* 在显示和无线服务启动前预留连续 DMA 空间。 */
    if (!s_asrc_pool) {
        asrc_pool_ensure();     /* 失败不致命：asrc_open() 会退回按需分配 */
    }

    if (xTaskCreatePinnedToCore(out_task, "audio_out", OUT_TASK_STACK, NULL, OUT_TASK_PRIO,
                                &s_task, OUT_TASK_CORE) != pdPASS) {
        vRingbufferDelete(s_pcm_rb);
        s_pcm_rb = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

RingbufHandle_t audio_output_pcm_ring(void)
{
    return s_pcm_rb;
}

void audio_output_session_begin(uint32_t gen)
{
    ring_drain();
    asrc_close();
    s_src_rate = 0;
    s_src_ch = 0;
    s_eos = false;
    s_flowing = false;
    s_played_bytes = 0;
    s_tl_base_ms = 0;
    s_asrc_err = 0;
    s_asrc_sat = 0;
    s_stats_ms = 0;
    s_stats_bytes = 0;
    s_stats_codec_us = 0;
    s_stats_asrc_us = 0;
    s_stats_asrc_cyc = 0;
    s_stats_wait_us = 0;
    s_stats_calls = 0;
    s_stats_gap_max_ms = 0;
    s_stats_last_ms = 0;
    s_codec_err = 0;
    if (s_route == AUDIO_OUT_SPEAKER) {
        bsp_audio_set_mute(false);      /* 起播解锁静音（stop 时才会静音） */
    }
    s_gen = gen;                        /* 最后置：置上之后任务才开始消费 */
}

void audio_output_session_end(void)
{
    ESP_LOGI(TAG, "session end (gen %u): drain + asrc teardown", (unsigned)s_gen);
    s_gen = 0;
    s_eos = false;
    asrc_close();
    s_src_rate = 0;
    s_src_ch = 0;
    ring_drain();
    ESP_LOGI(TAG, "session end done");
}

void audio_output_note_eos(uint32_t gen)
{
    if (gen == s_gen) {
        s_eos = true;
    }
}

void audio_output_flush(void)
{
    ring_drain();
}

void audio_output_note_seek(uint32_t pos_ms)
{
    s_tl_base_ms = pos_ms;
    s_played_bytes = 0;
    s_flowing = false;      /* UI 据此重新挂上"缓冲中…" */
    s_eos = false;
}

uint32_t audio_output_position_ms(void)
{
    return s_tl_base_ms + (uint32_t)(s_played_bytes / AUDIO_OUT_BYTES_PER_MS);
}

/* 歌曲信息页展示解码器上报的源格式。 */
bool audio_output_source_format(uint32_t *rate, uint8_t *channels, uint8_t *bits)
{
    if (!s_src_rate) {
        return false;
    }
    if (rate) {
        *rate = s_src_rate;
    }
    if (channels) {
        *channels = s_src_ch;
    }
    if (bits) {
        *bits = s_src_bits;
    }
    return true;
}

void audio_output_set_route(audio_out_t out)
{
    if (out == s_route) {
        return;
    }

    switch (out) {
    case AUDIO_OUT_SPEAKER:
        bt_service_media_stop();
        bsp_audio_set_mute(false);
        audio_output_pa(audio_engine_running());
        break;

    case AUDIO_OUT_BLUETOOTH:
        /* 先掐掉板载出声再起蓝牙（左右共用一个功放使能，同时出声就是回声） */
        bsp_audio_set_mute(true);
        bsp_audio_pa_enable(false);
        bt_service_media_start();
        /* 切到蓝牙时同步当前音量。 */
        bt_service_set_volume(s_volume);
        break;

    case AUDIO_OUT_USB:
        /* 先掐掉板载出声（与扬声器同时出声就是回声），蓝牙也停掉 */
        bsp_audio_set_mute(true);
        bsp_audio_pa_enable(false);
        bt_service_media_stop();
        /* 音量交给声卡自己（UAC volume control），与蓝牙 AVRCP 同一个思路 */
        usb_audio_set_volume(s_volume);
        break;

    case AUDIO_OUT_NONE:
    default:
        bsp_audio_set_mute(true);
        bsp_audio_pa_enable(false);
        break;
    }

    s_route = out;
    ESP_LOGI(TAG, "output route -> %d", (int)out);
}

audio_out_t audio_output_route(void)
{
    return s_route;
}

void audio_output_set_volume(int percent)
{
    if (percent < 0) {
        percent = 0;
    }
    if (percent > 100) {
        percent = 100;
    }
    s_volume = percent;
    if (s_route == AUDIO_OUT_SPEAKER) {
        bsp_audio_set_volume(percent);   /* 扬声器：ES8389 数字音量寄存器 */
    } else if (s_route == AUDIO_OUT_BLUETOOTH) {
        /* 支持 AVRCP 时由对端调节音量。 */
        bt_service_set_volume(percent);
    } else if (s_route == AUDIO_OUT_USB) {
        /* USB 声卡：走 UAC 的 volume control，同样不做逐样本缩放 */
        usb_audio_set_volume(percent);
    }
}

/* 对端音量事件只更新本地状态，避免回发形成循环。 */
void audio_output_note_peer_volume(int percent)
{
    if (percent < 0) {
        percent = 0;
    }
    if (percent > 100) {
        percent = 100;
    }
    s_volume = percent;
}

int audio_output_volume(void)
{
    return s_volume;
}

bool audio_output_flowing(void)
{
    return s_flowing;
}

uint64_t audio_output_played_bytes(void)
{
    return s_played_bytes;
}

void audio_output_pa(bool on)
{
    bsp_audio_pa_enable(on);
}

void audio_output_set_pcm_monitor(audio_service_pcm_cb_t cb, void *user)
{
    s_pcm_user = user;
    s_pcm_cb   = cb;
}
