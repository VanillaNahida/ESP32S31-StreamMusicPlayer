/* 横屏度量入口 */
#pragma once

#include "lvgl.h"

#if defined(CONFIG_APP_DISPLAY_ROTATION_90) || defined(CONFIG_APP_DISPLAY_ROTATION_270)
#define UI_W  (480)
#define UI_H  (800)
#define UI_IS_PORTRAIT (1)
#else
#define UI_W  (800)
#define UI_H  (480)
#define UI_IS_PORTRAIT (0)
#endif

/* 参考设计分辨率（仅本文件使用） */
#define UI_REF_W (800)
#define UI_REF_H (480)

/* 横向 / 纵向百分比 */
#define UI_PCT_X(p) ((p) * UI_W / 100)
#define UI_PCT_Y(p) ((p) * UI_H / 100)

/*
 * 关键尺寸：以参考横屏 800x480 为基准，按 UI_H / UI_W 等比缩放，
 * 保证旋转后比例关系不变。
 */
#define UI_PX_H(n) ((n) * UI_H / UI_REF_H)   /* 纵向按高度缩放 */
#define UI_PX_W(n) ((n) * UI_W / UI_REF_W)   /* 横向按宽度缩放 */

#define UI_STATUSBAR_H    UI_PX_H(32)    /* 状态栏高 */
#define UI_EDGE_HOTZONE   UI_PX_W(24)    /* 边缘手势热区（只有左边缘，见 ui_gesture.cc） */
#define UI_MIN_TOUCH      UI_PX_H(44)    /* 最小可点区域 */
#define UI_CC_PANEL_H     UI_PX_H(400)   /* 控制中心面板高 */
/*
 * 状态栏图标边长。
 *
 * 这是唯一一个不随 UI_H 缩放的尺寸：位图是按这个 px 值烘进固件的
 *   （assets/icons/icons.txt 里那 11 条），而 LVGL 运行期缩放是每帧都要重算的
 *   （AGENTS.md 第 7 节）。改这里就必须同步改 icons.txt 并重新生成，
 *   否则图标会被拉伸 —— 所以刻意不给它套 UI_PX_H()。
 */
#define UI_STATUS_ICON    (22)
#define UI_LIST_ROW_H     UI_PX_H(64)    /* 列表行高 */
#define UI_LIST_COVER     UI_PX_H(48)    /* 列表封面 */
#define UI_MINI_PLAYER_H  UI_PX_H(56)    /* 迷你播放条高（首页已按需求移除，保留给后续页面复用） */
#define UI_HOME_ICON      UI_PX_H(96)    /* 首页图标 */
#define UI_HOME_CELL_W    UI_PX_W(130)   /* 首页格宽 */
#define UI_HOME_CELL_H    UI_PX_H(140)   /* 首页格高 */
#define UI_PAGE_PAD       UI_PX_W(8)     /* 页面安全区（不放可点元素） */

/* 返回键圆心对齐 UI_TITLEBAR_MID，上下各伸出 UI_BACK_BTN_DIP，左侧避开手势热区。 */
#define UI_TITLEBAR_Y     (UI_STATUSBAR_H + UI_PAGE_PAD)   /* 这一条的顶（= 页面内容顶） */
#define UI_TITLEBAR_H     UI_PX_H(48)                      /* 导航栏高 */
#define UI_TITLEBAR_MID   (UI_TITLEBAR_Y + UI_TITLEBAR_H / 2)   /* 标题/按钮中线 */
#define UI_BACK_BTN_X     UI_EDGE_HOTZONE
/* 返回键尺寸与位图一致。 */
#define UI_BACK_BTN_SIZE  UI_PX_H(64)
/* 圆心落在导航栏中线上（与标题、页签、右上角按钮同一条线） */
#define UI_BACK_BTN_Y     (UI_TITLEBAR_MID - UI_BACK_BTN_SIZE / 2)
/*
 * 按钮悬到内容区的高度：栏下第一块控件要让开这么多。
 * 圆心在栏的中线上 ⇒ 下沿比栏的下沿多出 (按钮 - 栏高)/2；
 * 按钮比栏还矮时是 0（全在栏里）。
 */
#define UI_BACK_BTN_DIP   ((UI_BACK_BTN_SIZE) > (UI_TITLEBAR_H) \
                           ? (((UI_BACK_BTN_SIZE) - (UI_TITLEBAR_H)) / 2) : 0)
#define UI_HEADER_TEXT_X  (UI_BACK_BTN_X + UI_BACK_BTN_SIZE + UI_PX_W(8))

/* 主题色（深色） */
#define UI_COLOR_BG          lv_color_hex(0x0B0B10)
#define UI_COLOR_BG_ALT      lv_color_hex(0x121218)
#define UI_COLOR_SURFACE     lv_color_hex(0x1B1B22)
#define UI_COLOR_PILL        lv_color_hex(0x2A2A33)
#define UI_COLOR_PILL_LIGHT  lv_color_hex(0xE6E6EA)
#define UI_COLOR_FG          lv_color_hex(0xF2F2F6)
#define UI_COLOR_FG_DIM      lv_color_hex(0x8C8C97)
#define UI_COLOR_ACCENT      lv_color_hex(0xF5A623)
#define UI_COLOR_ACCENT_ALT  lv_color_hex(0xE0863A)

/* 首页图标配色（对应设计稿） */
#define UI_COLOR_ICON_MUSIC   lv_color_hex(0xE8973A)
#define UI_COLOR_ICON_ONLINE  lv_color_hex(0x3E9E86)
#define UI_COLOR_ICON_LOCAL   lv_color_hex(0x5B6FB5)
#define UI_COLOR_ICON_CALENDAR lv_color_hex(0xC0584B)
#define UI_COLOR_ICON_BT      lv_color_hex(0x4A6FA5)
#define UI_COLOR_ICON_SETTINGS lv_color_hex(0x6E6E78)

/* 状态栏图标使用单色位图着色。 */
#define UI_COLOR_STATUS_BT_LINK  lv_color_hex(0x64B5F6)

/* 位图字体从 fonts 分区映射，使用前须调用 ui_font_init。 */
#include "ui_font.h"

#define UI_FONT_TEXT   (&ui_font_text)
#define UI_FONT_TITLE  (&ui_font_text)
#define UI_FONT_CLOCK  (&lv_font_montserrat_40)
#define UI_FONT_NUM    (&lv_font_montserrat_20)
#define UI_FONT_SMALL  (&ui_font_text)

/*
 * 22 px 大标题：UI 重构稿（assets/UIDesign 里的那几张 svg）22~23 px 那一档
 * （播放器歌名、歌词当前行、歌单名、账号昵称）。
 *
 * 这是项目自带的中文 22 px 位图字体（fonts 分区里的 sc22），
 * 收 GB2312 第一级 + 符号 + ASCII；第一级之外的字自动 fallback 到 16 px 主字体
 * （同一个字、小一号，不会缺字）。字体本身的取舍见 tools/font/gen_subset.py 与
 * docs/ui-refactor-2026-11.md，分区/加载见 docs/font-partition.md。
 */
#define UI_FONT_TITLE_22 (&ui_font_title22)

#ifdef __cplusplus
extern "C" {
#endif

/* 创建页面后自检：LVGL 报告的分辨率与 UI_W 不一致时打警告（旋转配置最易踩的坑）*/
void ui_metrics_selfcheck(void);

#ifdef __cplusplus
}
#endif