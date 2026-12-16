/*
 * as_page_storage.cc —— 存储二级页（容量卡 / 占用条 / 卡的物理信息 / 热插拔重画）
 *
 * 原 app_settings.cc：
 *   - 存储详情页的说明注释（1381–1397）+ STORAGE_SD_POLL_MS
 *   - s_storage_body / s_storage_timer / s_storage_sd_gen（1399–1401）
 *   - storage_fmt_size_kb（1404–1418）→ 移到 as_fmt.cc，改名 as_fmt_size_kb
 *     （**纯逻辑**，与 as_fmt_bytes 放在一起，可 host 单测）
 *   - storage_add_info / storage_add_hint / storage_add_gauge / storage_rebuild /
 *     storage_on_rescan / storage_sd_tick / storage_on_delete / page_storage
 *     （1421–1625）**逐字搬迁**
 */
#include <stdint.h>
#include <stdio.h>

#include "esp_log.h"

#include "ui_core.h"
#include "ui_metrics.h"

#include "bsp.h"
#include "storage_service.h"   /* SD 热插拔：状态代次 + 重新检测入口 */

#include "as_fmt.h"
#include "as_page_shell.h"
#include "as_widgets.h"

static const char *TAG = "app_settings";

/*
 * 存储详情页（用户需求："存储需要设置为可点开，点击后显示 SD 卡的全部详细信息，
 * 包括总容量、可用容量，并绘制一个存储状态占用条"）。
 *
 * 构成：
 *   - 状态行：已挂载 / 未检测到；挂载点；文件系统
 *   - **容量卡**：`已用 x / 共 y` + **占用条** + `可用 z`（lv_bar；用了 90% 以上
 *     换成红色提醒快满）
 *   - **测速卡**：顺序读写测速（开始/停止、进度条、写入/读取速度；2026-12 加，
 *     见下面"顺序读写测速"一段）
 *   - 明细行：总容量 / 已用 / 可用 / 卡类型 / 数据线宽度 / 工作频率 / 卡容量 /
 *     卡片名称 / 序列号
 *   - 右上角"重新检测"：热插拔监控任务每 1.5 秒已经在试了，这个按钮是"立刻再试
 *     一次"的手动入口（storage_service_sd_rescan()，与监控任务共用一把锁）
 *
 * 页面进来读一次，之后由 storage_sd_tick 盯着 SD 状态代次：插拔卡（或换卡）
 * 会自动重画，不用退出去重进。
 *
 * 2026-12 新增：页面底部「顺序读写测速」卡（用户需求："在设置页的 SD 卡界面添加
 * 一个测速功能来测试 SD 卡的读写速度（顺序），可随时中断和结束后自动清理测试文件"）。
 * 测速任务归 storage_service（sd_bench.cc）—— 一次要读写十几 MB，不能占 LVGL 任务；
 * 本页只负责按钮/进度/结果。离开页面或拔卡时这里**只发中断请求**，删临时文件
 * 由任务自己在收尾里做（页面销毁后回调不能再碰已释放的控件）。
 */
#define STORAGE_SD_POLL_MS 500

static lv_obj_t *s_storage_body;
static lv_timer_t *s_storage_timer;
static uint32_t  s_storage_sd_gen;

/* 一行"图标 + 名称 + 右侧值"：直接复用 as_make_row / make_row（它自带右对齐的 value label） */
static void storage_add_info(const char *sym, uint32_t accent, const char *name, const char *value)
{
    lv_obj_t *val = NULL;
    as_make_row(s_storage_body, sym, accent, name, &val);
    if (val) {
        lv_label_set_text(val, value);
    }
}

/* 一句提示（未插卡 / 读容量失败时用），占满行的宽度、可换行 */
static void storage_add_hint(const char *text)
{
    lv_obj_t *h = lv_label_create(s_storage_body);
    lv_obj_set_style_text_font(h, UI_FONT_SMALL, LV_PART_MAIN);
    lv_obj_set_style_text_color(h, UI_COLOR_FG_DIM, LV_PART_MAIN);
    lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(h, LV_PCT(100));
    lv_label_set_text(h, text);
}

/* 容量卡：占用条 + 已用/总数 + 可用 */
static void storage_add_gauge(uint32_t total_kb, uint32_t free_kb)
{
    const uint32_t used_kb = (total_kb > free_kb) ? (total_kb - free_kb) : 0;
    const uint32_t pct     = total_kb ? (uint32_t)(((uint64_t)used_kb * 100u) / total_kb) : 0;
    /* ⚠ LVGL 9 的 lv_color_t 是**结构体**，不能用 uint32_t 存（老代码里 lv_color_hex()
     *   返回的就是 lv_color_t）—— 类型写 lv_color_t，后面直接传，别再套一次 lv_color_hex() */
    const lv_color_t tint = (pct >= 90u) ? lv_color_hex(0xB5504E) : UI_COLOR_ACCENT;

    lv_obj_t *card = lv_obj_create(s_storage_body);
    lv_obj_remove_style_all(card);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(card, UI_COLOR_SURFACE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(card, UI_PX_H(12), LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, UI_PX_H(14), LV_PART_MAIN);
    lv_obj_set_style_pad_row(card, UI_PX_H(10), LV_PART_MAIN);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    /* 第一行：左边"已用 x / 共 y"，右边大号百分比。
     * ⚠ 高度给常量、不要 LV_SIZE_CONTENT：这一行里的两个 label 是 lv_obj_align()
     *   按父容器尺寸定位的，而 LV_SIZE_CONTENT 的高度又要反过来由子对象算 ——
     *   这种"互相依赖"在 LVGL 里会算出 0 高（经典坑），直接给一个行高最省事。 */    lv_obj_t *line = lv_obj_create(card);
    lv_obj_remove_style_all(line);
    lv_obj_set_width(line, LV_PCT(100));
    lv_obj_set_height(line, UI_PX_H(32));
    lv_obj_remove_flag(line, LV_OBJ_FLAG_SCROLLABLE);

    char used[24];
    char total[24];
    char buf[72];
    as_fmt_size_kb(used_kb, used, sizeof(used));
    as_fmt_size_kb(total_kb, total, sizeof(total));
    snprintf(buf, sizeof(buf), "已用 %.16s / 共 %.16s", used, total);

    lv_obj_t *used_l = lv_label_create(line);
    lv_obj_set_style_text_font(used_l, UI_FONT_TEXT, LV_PART_MAIN);
    lv_obj_set_style_text_color(used_l, UI_COLOR_FG, LV_PART_MAIN);
    lv_label_set_text(used_l, buf);
    lv_obj_align(used_l, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *pct_l = lv_label_create(line);
    lv_obj_set_style_text_font(pct_l, UI_FONT_TITLE, LV_PART_MAIN);
    lv_obj_set_style_text_color(pct_l, tint, LV_PART_MAIN);
    lv_label_set_text_fmt(pct_l, "%u%%", (unsigned)pct);
    lv_obj_align(pct_l, LV_ALIGN_RIGHT_MID, 0, 0);

    /* 占用条：背景是"底槽"（PART_MAIN），填充是"已用"（PART_INDICATOR） */
    lv_obj_t *bar = lv_bar_create(card);
    lv_obj_set_size(bar, LV_PCT(100), UI_PX_H(16));
    lv_bar_set_range(bar, 0, 100);
    lv_bar_set_value(bar, (int32_t)pct, LV_ANIM_OFF);
    lv_obj_set_style_radius(bar, UI_PX_H(8), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, UI_COLOR_PILL, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(bar, UI_PX_H(8), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(bar, tint, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_INDICATOR);

    char freebuf[24];
    as_fmt_size_kb(free_kb, freebuf, sizeof(freebuf));
    lv_obj_t *free_l = lv_label_create(card);
    lv_obj_set_style_text_font(free_l, UI_FONT_SMALL, LV_PART_MAIN);
    lv_obj_set_style_text_color(free_l, UI_COLOR_FG_DIM, LV_PART_MAIN);
    lv_label_set_text_fmt(free_l, "可用 %.20s", freebuf);
}

/* ---------------------------------------------------------------- 顺序读写测速 */
/*
 * 控件指针：storage_rebuild() 会把 body 里的东西全删了重建（插拔卡），
 * 所以这些指针每次重建都要重新赋，删之前先置 NULL —— refresh() 只认"非空"。
 */
static lv_obj_t *s_bench_bar;       /* 进度条（0..1000） */
static lv_obj_t *s_bench_w_lbl;     /* "写入 12.3 MB/s" */
static lv_obj_t *s_bench_r_lbl;     /* "读取 20.1 MB/s" */
static lv_obj_t *s_bench_status;    /* 状态 / 说明 / 错误原因 */
static lv_obj_t *s_bench_btn;       /* 开始 / 停止 */
static lv_obj_t *s_bench_btn_lbl;   /* 按钮里的文字（as_make_flat_btn 的唯一子对象） */

/*
 * 把测速状态刷到卡片上。由 500 ms 的 storage_sd_tick 调，也在按钮点击后立刻调一次
 * （"开始/停止"的文字不能等半秒才变）。
 *
 * 用 as_label_set_if_changed 而不是 lv_label_set_text：这个函数每 500 ms 跑一次，
 * 内容大多数时候不变（尤其是"完成"之后），无条件重写会让堆和界面持续抖动。
 */
static void storage_bench_refresh(void)
{
    if (s_bench_btn == NULL) {
        return;     /* 没建（卡没挂载 / 页面已删） */
    }

    sd_bench_status_t st;
    storage_service_bench_status(&st);

    const bool running = (st.phase == SD_BENCH_WRITE) || (st.phase == SD_BENCH_READ);

    /* 进度条：done/total → 0..1000（千分比，进度看起来才连续） */
    int32_t permille = 0;
    if (st.total_bytes > 0) {
        permille = (int32_t)(((uint64_t)st.done_bytes * 1000u) / st.total_bytes);
        if (permille > 1000) {
            permille = 1000;
        }
    }
    lv_bar_set_value(s_bench_bar, permille, LV_ANIM_OFF);

    /* 两列速度：写阶段一结束就有写速度；读速度要等 DONE */
    char speed[24];
    char buf[128];
    if (st.write_kbps > 0) {
        as_fmt_speed_kbps(st.write_kbps, speed, sizeof(speed));
        snprintf(buf, sizeof(buf), "写入 %s", speed);
    } else {
        snprintf(buf, sizeof(buf), "写入 --");
    }
    as_label_set_if_changed(s_bench_w_lbl, buf);

    if (st.read_kbps > 0) {
        as_fmt_speed_kbps(st.read_kbps, speed, sizeof(speed));
        snprintf(buf, sizeof(buf), "读取 %s", speed);
    } else {
        snprintf(buf, sizeof(buf), "读取 --");
    }
    as_label_set_if_changed(s_bench_r_lbl, buf);

    /* 状态行：服务已经把中文原因写在 note 里，这里只补"进行到哪了" */
    switch (st.phase) {
    case SD_BENCH_WRITE:
    case SD_BENCH_READ: {
        char total[24];
        as_fmt_bytes(st.total_bytes, total, sizeof(total));
        const uint32_t pct = st.total_bytes
                                 ? (uint32_t)(((uint64_t)st.done_bytes * 100u) / st.total_bytes)
                                 : 0;
        snprintf(buf, sizeof(buf), "%s %u%% · 共 %s",
                 (st.phase == SD_BENCH_WRITE) ? "写入中…" : "读取中…",
                 (unsigned)pct, total);
        as_label_set_if_changed(s_bench_status, buf);
        break;
    }
    case SD_BENCH_DONE:
        snprintf(buf, sizeof(buf), "%s · 写 %u ms，读 %u ms",
                 st.note, (unsigned)st.write_ms, (unsigned)st.read_ms);
        as_label_set_if_changed(s_bench_status, buf);
        break;
    case SD_BENCH_ABORTED:
    case SD_BENCH_ERROR:
        as_label_set_if_changed(s_bench_status,
                                st.note[0] ? st.note : "没有跑起来（原因未知）");
        break;
    default:
        as_label_set_if_changed(
            s_bench_status,
            "点开始测速：写一个临时文件再读回，测顺序读写速度。\n"
            "测速期间别播放音乐 / 录像，结果才准；随时可停止，结束自动删除临时文件。");
        break;
    }

    /* 按钮：跑着 = 停止（红），否则 = 开始测速（橙）。
     * 橙底配深字，和首页图标那套配色一致（as_make_flat_btn 默认是浅字）。 */
    if (s_bench_btn_lbl) {
        lv_label_set_text(s_bench_btn_lbl, running ? "停止" : "开始测速");
    }
    lv_obj_set_style_bg_color(s_bench_btn,
                              running ? lv_color_hex(0xB5504E) : UI_COLOR_ACCENT,
                              LV_PART_MAIN);
}

/* 点"开始测速" / "停止"：一个按钮两态（跑着的时候随时能停） */
static void storage_on_bench(lv_event_t *e)
{
    (void)e;
    if (storage_service_bench_active()) {
        /* 只发请求，不等它退：任务在下一块（64 KB）边界停下并删临时文件 */
        storage_service_bench_abort();
    } else {
        sd_bench_status_t st;
        if (!storage_service_bench_start()) {
            /* 没卡 / 空间不足 / 任务建不起来：原因在 note 里（服务已写好人话） */
            storage_service_bench_status(&st);
            ui_toast(st.note[0] ? st.note : "测速启动失败", 2500);
        }
    }
    storage_bench_refresh();    /* 立刻更新按钮文字，别等 500 ms 的定时器 */
}

/* 测速卡：标题 + 两列结果 + 进度条 + 状态 + 开始/停止按钮 */
static void storage_add_bench(void)
{
    lv_obj_t *card = lv_obj_create(s_storage_body);
    lv_obj_remove_style_all(card);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(card, UI_COLOR_SURFACE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(card, UI_PX_H(12), LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, UI_PX_H(14), LV_PART_MAIN);
    lv_obj_set_style_pad_row(card, UI_PX_H(10), LV_PART_MAIN);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(card);
    lv_obj_set_style_text_font(title, UI_FONT_TEXT, LV_PART_MAIN);
    lv_obj_set_style_text_color(title, UI_COLOR_FG, LV_PART_MAIN);
    lv_label_set_text(title, "顺序读写测速");

    /*
     * 两列速度（左写右读）。行高给常量、不用 LV_SIZE_CONTENT：里面两个 label 是
     * lv_obj_align() 按父容器尺寸定位的，而父容器高度又要由子对象反推 —— 这种
     * 互相依赖在 LVGL 里会算出 0 高（容量卡那一行踩过同一个坑）。
     */
    lv_obj_t *speeds = lv_obj_create(card);
    lv_obj_remove_style_all(speeds);
    lv_obj_set_width(speeds, LV_PCT(100));
    lv_obj_set_height(speeds, UI_PX_H(28));
    lv_obj_remove_flag(speeds, LV_OBJ_FLAG_SCROLLABLE);

    s_bench_w_lbl = lv_label_create(speeds);
    lv_obj_set_style_text_font(s_bench_w_lbl, UI_FONT_TEXT, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_bench_w_lbl, UI_COLOR_FG, LV_PART_MAIN);
    lv_label_set_text(s_bench_w_lbl, "写入 --");
    lv_obj_align(s_bench_w_lbl, LV_ALIGN_LEFT_MID, 0, 0);

    s_bench_r_lbl = lv_label_create(speeds);
    lv_obj_set_style_text_font(s_bench_r_lbl, UI_FONT_TEXT, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_bench_r_lbl, UI_COLOR_FG, LV_PART_MAIN);
    lv_label_set_text(s_bench_r_lbl, "读取 --");
    lv_obj_align(s_bench_r_lbl, LV_ALIGN_RIGHT_MID, 0, 0);

    /* 进度条（千分比） */
    s_bench_bar = lv_bar_create(card);
    lv_obj_set_size(s_bench_bar, LV_PCT(100), UI_PX_H(10));
    lv_bar_set_range(s_bench_bar, 0, 1000);
    lv_bar_set_value(s_bench_bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_radius(s_bench_bar, UI_PX_H(5), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_bench_bar, UI_COLOR_PILL, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_bench_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_bench_bar, UI_PX_H(5), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_bench_bar, UI_COLOR_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_bench_bar, LV_OPA_COVER, LV_PART_INDICATOR);

    s_bench_status = lv_label_create(card);
    lv_obj_set_style_text_font(s_bench_status, UI_FONT_SMALL, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_bench_status, UI_COLOR_FG_DIM, LV_PART_MAIN);
    lv_label_set_long_mode(s_bench_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_bench_status, LV_PCT(100));
    lv_label_set_text(s_bench_status, "");

    s_bench_btn = as_make_flat_btn(card, "开始测速", storage_on_bench, NULL);
    lv_obj_set_size(s_bench_btn, LV_PCT(100), UI_PX_H(44));
    lv_obj_set_style_bg_color(s_bench_btn, UI_COLOR_ACCENT, LV_PART_MAIN);
    /*
     * 按钮里的文字：as_make_flat_btn 只造"按钮 + 一个居中的 label"，这里直接拿
     * 那个子对象去改文案（停止 / 开始测速）。只有一个子对象，下标 0 是稳定的。
     */
    s_bench_btn_lbl = lv_obj_get_child(s_bench_btn, 0);
    if (s_bench_btn_lbl) {
        lv_obj_set_style_text_color(s_bench_btn_lbl, lv_color_hex(0x14141A), LV_PART_MAIN);
    }

    storage_bench_refresh();    /* 按当前状态填（可能是刚跑完/正在跑） */
}

static void storage_rebuild(void)
{
    if (!s_storage_body) {
        return;
    }
    lv_obj_clean(s_storage_body);      /* 旧的容量卡/行/测速卡都在这里被删掉 */
    /* 这些控件已经随 body 一起销毁：先清指针，refresh() 只认"非空" */
    s_bench_bar     = NULL;
    s_bench_w_lbl   = NULL;
    s_bench_r_lbl   = NULL;
    s_bench_status  = NULL;
    s_bench_btn     = NULL;
    s_bench_btn_lbl = NULL;

    if (!storage_service_sd_is_mounted()) {
        /*
         * 卡没了：正在跑的测速没必要硬撑（后面的文件操作只会连续失败），
         * 发个中断让它尽快收尾 —— **删临时文件仍是任务自己的事**（本页可能马上
         * 就被 pop 掉，不能再依赖这里的回调）。
         */
        storage_service_bench_abort();
        storage_add_info(LV_SYMBOL_SD_CARD, 0x5B6FB5, "SD 卡", "未检测到");
        storage_add_hint("没插卡，或者卡接触不良。\n插好卡后点右上角「重新检测」。");
        return;
    }

    uint32_t total_kb = 0, free_kb = 0;
    if (bsp_sdcard_capacity_kb(&total_kb, &free_kb) != ESP_OK || total_kb == 0) {
        storage_service_bench_abort();
        storage_add_info(LV_SYMBOL_SD_CARD, 0x5B6FB5, "SD 卡", "已挂载");
        storage_add_hint("读文件系统容量失败（卡可能已被拔出）。点右上角「重新检测」再试。");
        return;
    }

    char buf[40];
    storage_add_info(LV_SYMBOL_SD_CARD, 0x3E9E86, "状态", "已挂载");
    storage_add_info(LV_SYMBOL_DIRECTORY, 0x5B6FB5, "挂载点", bsp_sdcard_mount_point());
    storage_add_info(LV_SYMBOL_FILE, 0x6E6E78, "文件系统", "FATFS");

    storage_add_gauge(total_kb, free_kb);

    /*
     * 测速卡紧跟容量卡：这一页很长（下面还有容量明细 + 卡的物理信息），
     * 放到最底下的话用户得划过七八行才看得到按钮 —— 那等于藏起来了。
     * 容量卡之后是它，进入页面滚一点点就能看到"开始测速"。
     */
    storage_add_bench();

    as_fmt_size_kb(total_kb, buf, sizeof(buf));
    storage_add_info(LV_SYMBOL_DRIVE, 0x3E9E86, "总容量", buf);
    as_fmt_size_kb(total_kb - free_kb, buf, sizeof(buf));
    storage_add_info(LV_SYMBOL_BARS, 0xE8973A, "已用容量", buf);
    as_fmt_size_kb(free_kb, buf, sizeof(buf));
    storage_add_info(LV_SYMBOL_SAVE, 0x5B6FB5, "可用容量", buf);

    /* 卡的物理信息（BSP 里照抄 IDF 的解码口径，取不到就少显示几行） */
    bsp_sd_card_info_t ci;
    if (bsp_sdcard_card_info(&ci) == ESP_OK) {
        if (ci.type[0]) {
            storage_add_info(LV_SYMBOL_SD_CARD, 0x6E6E78, "卡类型", ci.type);
        }
        if (ci.bus_width > 0) {
            snprintf(buf, sizeof(buf), "%d-bit%s", ci.bus_width, ci.ddr ? " DDR" : "");
            storage_add_info(LV_SYMBOL_LIST, 0x6E6E78, "数据线宽度", buf);
        }
        if (ci.freq_khz > 0) {
            snprintf(buf, sizeof(buf), "%d.%d MHz", ci.freq_khz / 1000,
                     (ci.freq_khz % 1000) / 100);
            storage_add_info(LV_SYMBOL_LOOP, 0x6E6E78, "工作频率", buf);
        }
        if (ci.card_bytes > 0) {
            as_fmt_size_kb((uint32_t)(ci.card_bytes / 1024u), buf, sizeof(buf));
            storage_add_info(LV_SYMBOL_DRIVE, 0x6E6E78, "卡容量（CSD）", buf);
        }
        if (ci.name[0]) {
            storage_add_info(LV_SYMBOL_EDIT, 0x6E6E78, "卡片名称", ci.name);
        }
        if (ci.serial) {
            snprintf(buf, sizeof(buf), "0x%08X", (unsigned)ci.serial);
            storage_add_info(LV_SYMBOL_BARS, 0x6E6E78, "序列号", buf);
        }
    }
}

static void storage_on_rescan(lv_event_t *e)
{
    (void)e;
    /*
     * 走 storage_service 的入口而不是直接 bsp_sdcard_mount()：那边和热插拔
     * 监控任务共用一把锁，不会出现"按钮和轮询同时去 init 同一个 SDMMC 设备"。
     * 已挂载时它什么都不做，返回 true。
     */
    const bool mounted = storage_service_sd_rescan();
    const uint32_t gen = storage_service_sd_generation();
    if (gen != s_storage_sd_gen) {
        storage_service_bench_reset();  /* 换了张卡：上一次的速度不属于它 */
    }
    s_storage_sd_gen = gen;
    storage_rebuild();
    ui_toast(mounted ? "已检测到 SD 卡" : "还是没检测到 SD 卡", 1800);
}

/*
 * SD 热插拔：插拔之后这张卡的信息要跟着变，不用退出去重进。
 * 状态栏会弹 Toast，这边只负责把这一页重画。
 */
static void storage_sd_tick(lv_timer_t *t)
{
    (void)t;
    const uint32_t gen = storage_service_sd_generation();
    if (gen != s_storage_sd_gen) {
        s_storage_sd_gen = gen;
        /* 插拔/换卡：上一次的读写速度是上一张卡的，清回 IDLE 再重建 */
        storage_service_bench_reset();
        storage_rebuild();      /* 重建时会把测速卡按当前状态填好 */
        return;
    }
    /* 卡没变：只刷测速卡的进度/速度（500 ms 一次，够看；按钮点击后另有即时刷新） */
    storage_bench_refresh();
}

static void storage_on_delete(lv_event_t *e)
{
    (void)e;
    /*
     * 离开页面：正在跑的测速停掉 —— 否则用户切到别的页面后这张卡还在被连续写
     * （退卡/播放都会变慢）。请求中断后任务自己删临时文件，页面这边不等它。
     */
    storage_service_bench_abort();
    s_storage_body  = NULL;
    s_bench_bar     = NULL;
    s_bench_w_lbl   = NULL;
    s_bench_r_lbl   = NULL;
    s_bench_status  = NULL;
    s_bench_btn     = NULL;
    s_bench_btn_lbl = NULL;
    if (s_storage_timer) {
        lv_timer_delete(s_storage_timer);
        s_storage_timer = NULL;
    }
}

lv_obj_t *page_storage(void)
{
    lv_obj_t *scr  = as_make_screen();
    lv_obj_t *body = as_page_shell(scr, "存储", "重新检测", storage_on_rescan);
    s_storage_body = body;
    s_storage_sd_gen = storage_service_sd_generation();
    if (!s_storage_timer) {
        s_storage_timer = lv_timer_create(storage_sd_tick, STORAGE_SD_POLL_MS, NULL);
    }
    storage_rebuild();
    lv_obj_add_event_cb(scr, storage_on_delete, LV_EVENT_DELETE, NULL);
    ESP_LOGI(TAG, "storage page created (mounted=%d)", (int)storage_service_sd_is_mounted());
    return scr;
}
