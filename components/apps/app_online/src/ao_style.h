/* 在线音乐页面共用样式。 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 配色 */
/*
 * 页面底色：#132C3F（2026-11 用户指定）。
 *
 * 沿革：原来是设计稿那套斜向三段渐变（#132536 → #0E1722 → #0A0F16），
 * 用户看过真机后要求"在线音乐的蓝色背景改成 #132C3F"—— 于是这里改成单色铺底。
 * 层次感由右上角那团 #2878A8 径向光晕（ao_style_glow）提供，不再靠渐变。
 */
#define AO_C_BG        0x132C3F
#define AO_C_GLOW      0x2878A8
#define AO_C_ACCENT    0x63C5FF
#define AO_C_CYAN_TXT  0xA5D8FF
#define AO_C_DANGER    0xE5535B
#define AO_C_OK        0x3E9E86

/* 背景 */

/*
 * 给 screen 铺底色：#132C3F 单色（2026-11 用户指定，见 AO_C_BG）。
 * 会先把 screen 的样式全清掉（等价 ui_screen_apply_default_bg 的第一步），
 *   所以必须在设置 screen 的 pad/flex 之前调。
 */
void ao_style_screen_bg(lv_obj_t *scr);

/*
 * 右上角那团径向光晕（#2878A8，中心 (25%,45%) 或 (80%,15%)，半径 55%，
 * 渐隐到 0）。返回的对象已经摆满 parent 并不参与父容器的 flex/grid 布局，
 * 调用方建完其它子对象即可（先建它 = 画在最底层）。
 *
 * @param cx_pct 光晕圆心 x（百分比，设计稿里主界面 80%、播放器 25% 等）
 * @param cy_pct 光晕圆心 y（百分比）
 * @param opa    最亮处的透明度（设计稿 22%~38%）
 */
lv_obj_t *ao_style_glow(lv_obj_t *parent, int cx_pct, int cy_pct, lv_opa_t opa);

/* 文本 */

/* 小标题（12 px / 白 45%）："歌单 · 14 个"、"历史搜索" 这类。 */
lv_obj_t *ao_style_caption(lv_obj_t *parent, const char *text);

/* 加载状态提示。 */
const char *ao_style_loading_text(void);

/*
 * 大标题字体（设计稿 22 px 那一档）：项目自带的 22 px 中文位图字体，
 * 生僻字自动落到 16 px 主字体（见 ui_metrics.h 的 UI_FONT_TITLE_22）。
 * 保留 text 参数是为了调用点整齐，目前不影响返回值。
 */
const lv_font_t *ao_style_title_font(const char *text);

/* 控件 */

/* 白 6% / 圆角 16 的卡片（账号信息卡、设置卡片那种）。 */
lv_obj_t *ao_style_card(lv_obj_t *parent, int x, int y, int w, int h, int radius);

/*
 * 歌单封面卡片（歌单曲目详情页的左上角）：设计稿的斜向蓝渐变 #2FA4E7 → #174E78、
 * 圆角 18。没有真封面时它就是"占位封面"，卡片里再叠歌单名与类型小字。
 */
void ao_style_cover_card(lv_obj_t *box, int radius);

/* 只有一行居中文字的行（"上一页 / 下一页 / 重试"这种导航行，扁平风格）。 */
lv_obj_t *ao_style_text_row(lv_obj_t *parent, const char *text);

/*
 * 歌单列表的一行（在线音乐主界面 / 我的歌单 / 我添加的歌单共用）：
 *
 *   [●] 每日推荐                                  根据你的口味每天更新
 *   ────────────────────────────────────────────────────────────
 *
 * @param first    true = 首行：白 6% 圆角块 + 左侧青点（设计稿的高亮态）
 * @param divider  true = 行底画 7% 白分割线（最后一行传 false）
 */
lv_obj_t *ao_style_playlist_row(lv_obj_t *parent, const char *title, const char *sub,
                                bool first, bool divider);

/*
 * 歌单详情里的一行曲目（设计稿：序号 / 歌名 / 右侧歌手 / 分割线）：
 *
 *   01  绝对占有 相对自由                                     陈粒
 *   ────────────────────────────────────────────────────────────
 *
 * @param no      序号（1 起），高亮行（first）的序号用强调色
 * @param first   true = 高亮行（设计稿里第一首就是高亮态）
 */
lv_obj_t *ao_style_song_row(lv_obj_t *parent, int no, const char *title, const char *artist,
                            bool first, bool divider);

/* 胶囊按钮（设计稿的"全部播放"、"切换账号 / 重新登录"那一类）。
 * fill / border 传 0 表示不画；radius 传 0 表示"整圆角"(h/2)。 */
lv_obj_t *ao_style_pill(lv_obj_t *parent, int w, int h, int radius, const char *text,
                        uint32_t fill, lv_opa_t fill_opa, uint32_t border,
                        lv_opa_t border_opa, uint32_t text_color);

/* 列表滚动时暂停长歌名跑马灯。 */
void ao_style_marquee_attach(lv_obj_t *list);
void ao_style_marquee_detach_all(void);

#ifdef __cplusplus
}
#endif