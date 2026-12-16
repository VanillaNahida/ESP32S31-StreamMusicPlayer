/*
 * sd_bench.cc —— SD 卡顺序读写测速（设置 → 存储 → 「顺序读写测速」）
 *
 * 需求（2026-12，用户原话）："在设置页的 SD 卡界面添加一个测速功能来测试 SD 卡的
 * 读写速度（顺序），可随时中断和结束后自动清理测试文件。"
 *
 * 为什么单独开一个任务，而不是在 LVGL 任务里同步跑：
 *   - 一次要写 16 MB、再读回 16 MB。慢卡上这是十几秒，放在 LVGL 任务里整个界面
 *     会僵住（触摸、时钟、动画全停）；而且连续 I/O 也不能靠"每块 vTaskDelay(1)"
 *     让 CPU —— 那样量出来的是调度开销，不是卡的速度。
 *   - "随时中断"要求停下得够快：任务在**每 64 KB 一块**之间检查一次中断标志，
 *     从点停止到真正停下最多一块（几毫秒）。
 *   - "结束后自动清理"必须是**同一个任务**的责任：正常结束、用户中断、卡被拔出，
 *     三条路最后都走到同一段收尾代码里 remove() 临时文件。
 *
 * 线程与内存纪律（AGENTS.md 第 7 节）：
 *   - 任务只碰 SD/FATFS、不写 NVS/flash ⇒ 栈放 PSRAM（xTaskCreatePinnedToCoreWithCaps
 *     + vTaskDeleteWithCaps 自删），内部 RAM 一点不占。
 *   - 64 KB 读写缓冲同样在 PSRAM（相机把 JPEG 从 PSRAM 直接 fwrite 到卡，同一条路）。
 *   - 状态结构由任务写、UI 读，用一把小互斥锁串起来（每次拿锁几微秒，不影响吞吐）。
 *
 * 测法（"顺序" = 连续块、不 seek）：
 *   1. 写：fopen "wb" → 循环 fwrite 64 KB 块直到 total → fflush + fsync。
 *      **fsync 必须算在计时里**：FATFS 会把 FAT 表/目录项缓存一阵
 *      （CONFIG_FATFS_PER_FILE_CACHE），不刷下去量到的是内存速度。
 *   2. 读：fopen "rb" → 循环 fread 64 KB 直到 total。读的正是刚写的那个文件，
 *      顺便验证写进去的东西读得回来。
 *   3. remove() 临时文件。文件名以 '.' 开头（`.sd_bench.tmp`）—— storage_service_browse()
 *      跳过隐藏项，所以本地音乐 / 图库里不会出现这个文件。
 *
 * 文件大小：目标 16 MB，但最多只用**剩余空间的 1/4**，下限 1 MB（小于这个就只剩
 * 调度抖动）。写之前先看容量，不会把用户的卡写满。
 */
#include "storage_service.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>     /* fsync / fileno */

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "bsp.h"

static const char *TAG = "sd_bench";

/* 一块 64 KB：FATFS 簇通常 32 KB，一次写跨两个簇，把"每块一次 diskio 调用"的
 * 固定开销摊薄；再大只是把时间挪进内存拷贝，对测量没帮助。 */
#define BENCH_CHUNK_BYTES   (64u * 1024u)
/* 目标文件 16 MB：够长，能盖过 FAT 目录缓存的瞬时影响；慢卡 ~8 s、快卡 <1 s。 */
#define BENCH_TARGET_BYTES  (16u * 1024u * 1024u)
/* 最少 1 MB：再小就量不出卡的真实速度了 */
#define BENCH_MIN_BYTES     (1u * 1024u * 1024u)
/* 最多用剩余空间的 1/4：测速不该把卡写满（其余是用户的歌/照片） */
#define BENCH_FREE_DIV      4u
#define BENCH_TASK_STACK    4096
#define BENCH_TASK_PRIO     3       /* 高于 SD 监控任务(2)、低于解码/UI，别抢音频 */
#define BENCH_FILE_NAME     ".sd_bench.tmp"
#define BENCH_PATH_MAX      64

/* 状态：任务写、UI 读 —— 用一把锁保证 UI 拿到的是自洽快照 */
static SemaphoreHandle_t s_lock;
static sd_bench_status_t s_st;
static char              s_path[BENCH_PATH_MAX];
static uint32_t          s_total_bytes;
static volatile bool     s_abort;    /* UI 写、任务读：请求中断 */
static volatile bool     s_active;   /* 任务还活着（含"已请求中断、还在收尾"的窗口） */

static void bench_lock(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

static void bench_unlock(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

/* 刷进度（阶段 + 已处理字节）。任务每块调一次。 */
static void bench_publish_progress(sd_bench_phase_t phase, uint32_t done, uint32_t total)
{
    bench_lock();
    s_st.phase       = phase;
    s_st.done_bytes  = done;
    s_st.total_bytes = total;
    bench_unlock();
}

/* 写阶段一结束就把写速度亮出去（读阶段还要几秒，用户不该干等） */
static void bench_publish_write(uint32_t ms, uint32_t kbps)
{
    bench_lock();
    s_st.write_ms   = ms;
    s_st.write_kbps = kbps;
    bench_unlock();
}

/*
 * 收尾：写最终状态 → 清中断标志 → 放掉 active → 删自己。
 *
 * 顺序要紧：**先写状态再放 active**。UI 看到 active == false 就认为可以再点"开始"，
 * 那时它读到的必然是这次的结果（下一次 start 会重置状态）。
 * 本函数不返回（自删任务）。
 */
static void bench_finish(sd_bench_phase_t phase, const char *note,
                         uint32_t wr_ms, uint32_t wr_kbps,
                         uint32_t rd_ms, uint32_t rd_kbps)
{
    bench_lock();
    s_st.phase      = phase;
    s_st.write_ms   = wr_ms;
    s_st.write_kbps = wr_kbps;
    s_st.read_ms    = rd_ms;
    s_st.read_kbps  = rd_kbps;
    if (phase == SD_BENCH_DONE) {
        s_st.done_bytes = s_st.total_bytes;    /* 进度条画满 */
    }
    snprintf(s_st.note, sizeof(s_st.note), "%s", note ? note : "");
    bench_unlock();

    s_abort  = false;      /* 留给下一次，别让上一次的中断请求带进来 */
    s_active = false;
    vTaskDeleteWithCaps(NULL);
}

/* 开始前就被拒绝（没卡 / 空间不够 / 任务建不起来）：写一条 ERROR 状态，UI 直接 Toast */
static bool bench_fail(const char *note)
{
    bench_lock();
    memset(&s_st, 0, sizeof(s_st));
    s_st.phase = SD_BENCH_ERROR;
    snprintf(s_st.note, sizeof(s_st.note), "%s", note);
    bench_unlock();
    ESP_LOGW(TAG, "bench refused: %s", note);
    return false;
}

/* 字节数 + 微秒 → 毫秒（四舍五入，最小 1）+ KB/s（整数运算，不用浮点） */
static void bench_speed(uint32_t bytes, int64_t us, uint32_t *out_ms, uint32_t *out_kbps)
{
    if (us <= 0) {
        us = 1;
    }
    *out_ms = (uint32_t)((us + 500) / 1000);
    if (*out_ms == 0) {
        *out_ms = 1;
    }
    /* 16 MB 级别乘 1e6 用 uint64 中间量，不会溢出 */
    *out_kbps = (uint32_t)(((uint64_t)bytes * 1000000ull) / ((uint64_t)us * 1024ull));
}

/*
 * 顺序写。返回 false 表示失败或中断（*aborted 区分两者）。
 * 计时包住 fflush + fsync（见文件头）。
 */
static bool bench_write(const uint8_t *buf, uint32_t total,
                        uint32_t *out_ms, uint32_t *out_kbps, bool *aborted)
{
    FILE *f = fopen(s_path, "wb");
    if (f == NULL) {
        ESP_LOGE(TAG, "fopen(%s, wb) 失败: errno=%d", s_path, errno);
        return false;
    }

    bool     ok   = true;
    uint32_t done = 0;
    const int64_t t0 = esp_timer_get_time();

    while (done < total) {
        if (s_abort) {
            *aborted = true;
            ok = false;
            break;
        }
        uint32_t want = total - done;
        if (want > BENCH_CHUNK_BYTES) {
            want = BENCH_CHUNK_BYTES;
        }
        if (fwrite(buf, 1, want, f) != want) {
            ESP_LOGE(TAG, "fwrite 失败 at %u/%u: errno=%d",
                     (unsigned)done, (unsigned)total, errno);
            ok = false;
            break;
        }
        done += want;
        bench_publish_progress(SD_BENCH_WRITE, done, total);
    }

    if (ok) {
        /* fsync 走 vfs_fat_fsync() → f_sync()，写模式的文件同样适用 */
        if (fflush(f) != 0 || fsync(fileno(f)) != 0) {
            ESP_LOGE(TAG, "flush/fsync 失败: errno=%d", errno);
            ok = false;
        }
    }
    const int64_t us = esp_timer_get_time() - t0;
    fclose(f);

    if (!ok) {
        return false;
    }
    bench_speed(done, us, out_ms, out_kbps);
    return true;
}

/*
 * 顺序读（读刚写的那个文件）。返回 false 表示失败或中断。
 * 只读 total 字节：文件短了（写被截断 / 卡坏了）按失败算，不拿"读得快"糊弄用户。
 */
static bool bench_read(uint8_t *buf, uint32_t total,
                       uint32_t *out_ms, uint32_t *out_kbps, bool *aborted)
{
    FILE *f = fopen(s_path, "rb");
    if (f == NULL) {
        ESP_LOGE(TAG, "fopen(%s, rb) 失败: errno=%d", s_path, errno);
        return false;
    }

    bool     ok   = true;
    uint32_t done = 0;
    const int64_t t0 = esp_timer_get_time();

    while (done < total) {
        if (s_abort) {
            *aborted = true;
            ok = false;
            break;
        }
        uint32_t want = total - done;
        if (want > BENCH_CHUNK_BYTES) {
            want = BENCH_CHUNK_BYTES;
        }
        const size_t n = fread(buf, 1, want, f);
        if (n == 0) {
            ESP_LOGE(TAG, "fread 提前结束 at %u/%u (ferror=%d)",
                     (unsigned)done, (unsigned)total, (int)ferror(f));
            ok = false;
            break;
        }
        done += (uint32_t)n;
        bench_publish_progress(SD_BENCH_READ, done, total);
    }
    const int64_t us = esp_timer_get_time() - t0;
    fclose(f);

    if (!ok) {
        return false;
    }
    bench_speed(done, us, out_ms, out_kbps);
    return true;
}

static void bench_task(void *arg)
{
    (void)arg;
    const uint32_t total = s_total_bytes;
    uint32_t wr_ms = 0, wr_kbps = 0, rd_ms = 0, rd_kbps = 0;
    bool     aborted = false;

    /* 上一次如果整机掉电，这里会留下半截文件：先删掉，别往旧内容上续写 */
    remove(s_path);

    uint8_t *buf = (uint8_t *)heap_caps_malloc(BENCH_CHUNK_BYTES,
                                               MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buf == NULL) {
        ESP_LOGE(TAG, "PSRAM 分配 %u 字节失败", (unsigned)BENCH_CHUNK_BYTES);
        bench_finish(SD_BENCH_ERROR, "PSRAM 不足（测速要 64 KB 缓冲）", 0, 0, 0, 0);
        return;     /* 走不到：bench_finish 自删任务 */
    }
    /* 写非零数据：全零块在部分卡/FTL 上会被当"没写过"处理，测出来偏快 */
    memset(buf, 0x5A, BENCH_CHUNK_BYTES);

    ESP_LOGI(TAG, "bench start: %u bytes -> %s", (unsigned)total, s_path);

    const bool wr_ok = bench_write(buf, total, &wr_ms, &wr_kbps, &aborted);
    if (wr_ok) {
        bench_publish_write(wr_ms, wr_kbps);   /* 写结果先亮出来 */
    }
    const bool rd_ok = wr_ok && bench_read(buf, total, &rd_ms, &rd_kbps, &aborted);

    heap_caps_free(buf);
    buf = NULL;

    /*
     * ★ "结束后自动清理"就落在这三行：成功 / 中断 / 出错都删。
     * 文件本来就不存在（开始后立刻被中断、还没 fopen）也算清理完成 —— 别让用户
     * 看到"临时文件没删掉"这种吓人的话。
     */
    const int  rm_rc   = remove(s_path);
    const bool cleaned = (rm_rc == 0) || (errno == ENOENT);

    if (aborted) {
        ESP_LOGI(TAG, "bench aborted (cleaned=%d)", (int)cleaned);
        bench_finish(SD_BENCH_ABORTED,
                     cleaned ? "已中断，临时文件已删除"
                             : "已中断（临时文件没删掉，卡可能已被拔出）",
                     wr_ms, wr_kbps, 0, 0);
        return;
    }
    if (!wr_ok) {
        ESP_LOGE(TAG, "bench write failed");
        bench_finish(SD_BENCH_ERROR,
                     "写入失败（卡只读 / 空间不足 / 卡被拔出？）",
                     0, 0, 0, 0);
        return;
    }
    if (!rd_ok) {
        ESP_LOGE(TAG, "bench read failed");
        bench_finish(SD_BENCH_ERROR, "读取失败（卡可能已被拔出）", wr_ms, wr_kbps, 0, 0);
        return;
    }

    ESP_LOGI(TAG, "bench done: write %u KB/s (%u ms), read %u KB/s (%u ms)",
             (unsigned)wr_kbps, (unsigned)wr_ms, (unsigned)rd_kbps, (unsigned)rd_ms);
    bench_finish(SD_BENCH_DONE,
                 cleaned ? "完成，临时文件已删除" : "完成（临时文件没删掉，卡可能已被拔出）",
                 wr_ms, wr_kbps, rd_ms, rd_kbps);
}

bool storage_service_bench_start(void)
{
    if (s_lock == NULL) {
        /* 只在 UI 任务里建（start/abort/status 都从 LVGL 任务调），没有并发建锁的问题 */
        s_lock = xSemaphoreCreateMutex();
    }
    if (s_active) {
        /* 上一次还在收尾（比如刚点停止就点开始）：别重入，UI 会显示"停止中" */
        return false;
    }
    if (!storage_service_sd_is_mounted()) {
        return bench_fail("SD 卡没有挂载，先插卡");
    }

    uint32_t total_kb = 0;
    uint32_t free_kb  = 0;
    if (bsp_sdcard_capacity_kb(&total_kb, &free_kb) != ESP_OK || free_kb == 0) {
        return bench_fail("读不到 SD 卡剩余空间（卡被拔出了？）");
    }

    /* 目标 16 MB，但最多用剩余空间的 1/4；向下取整到 64 KB 的整数倍 */
    uint64_t bytes  = BENCH_TARGET_BYTES;
    const uint64_t budget = ((uint64_t)free_kb * 1024ull) / BENCH_FREE_DIV;
    if (bytes > budget) {
        bytes = budget;
    }
    bytes = (bytes / BENCH_CHUNK_BYTES) * BENCH_CHUNK_BYTES;
    if (bytes < BENCH_MIN_BYTES) {
        /* 1 MB 文件 × BENCH_FREE_DIV = 至少 4 MB 可用，否则测出来全是调度抖动 */
        return bench_fail("剩余空间不足，测速至少要 4 MB 可用");
    }

    snprintf(s_path, sizeof(s_path), "%s/%s", bsp_sdcard_mount_point(), BENCH_FILE_NAME);
    s_total_bytes = (uint32_t)bytes;

    const uint32_t tenths = (uint32_t)(((uint64_t)s_total_bytes * 10ull) / (1024ull * 1024ull));
    bench_lock();
    memset(&s_st, 0, sizeof(s_st));
    s_st.phase       = SD_BENCH_WRITE;
    s_st.total_bytes = s_total_bytes;
    snprintf(s_st.note, sizeof(s_st.note), "测试文件 %u.%u MB（测完自动删除）",
             (unsigned)(tenths / 10u), (unsigned)(tenths % 10u));
    bench_unlock();

    s_abort  = false;
    s_active = true;    /* 必须在建任务之前置位：任务一起来就可能已经跑完了 */

    /* 只碰 FATFS、不写 flash ⇒ 栈放 PSRAM；自删时必须用 vTaskDeleteWithCaps */
    if (xTaskCreatePinnedToCoreWithCaps(bench_task, "sd_bench", BENCH_TASK_STACK, NULL,
                                        BENCH_TASK_PRIO, NULL, 0,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        s_active = false;
        return bench_fail("测速任务创建失败（内部内存不足）");
    }
    ESP_LOGI(TAG, "bench task started: %s", s_path);
    return true;
}

void storage_service_bench_abort(void)
{
    if (!s_active) {
        return;                     /* 没在跑：不留一个会误伤下一次的请求 */
    }
    s_abort = true;                 /* 任务在下一块边界看到它，收尾后落到 ABORTED */
    ESP_LOGI(TAG, "bench abort requested");
}

bool storage_service_bench_active(void)
{
    return s_active;
}

void storage_service_bench_status(sd_bench_status_t *out)
{
    if (out == NULL) {
        return;
    }
    bench_lock();
    *out = s_st;
    bench_unlock();
}

void storage_service_bench_reset(void)
{
    if (s_active) {
        /* 正在跑：结果马上会被任务覆盖，清掉没意义，还会让 UI 闪一下 */
        return;
    }
    bench_lock();
    memset(&s_st, 0, sizeof(s_st));
    s_st.phase = SD_BENCH_IDLE;
    bench_unlock();
}
