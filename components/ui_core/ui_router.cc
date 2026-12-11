/*
 * ui_router.cc —— 页面栈路由
 *
 * 维护页面栈，避免 lv_screen_load 的不可控性；返回手势需要"上一层"做视差背景，
 * 所以栈必须自己管理（保留上一屏对象而不是立刻删除）。
 */
#include "ui_core.h"
#include "ui_internal.h"

#include "esp_log.h"
#include "ui_metrics.h"

static const char *TAG = "ui_router";

#define UI_ROUTER_MAX 8

/*
 * 页面切换：**不做过渡动画**（2026-12 需求），直接切屏。
 *
 * 原先 push 走 lv_screen_load_anim(OVER_LEFT)、pop 走 OUT_RIGHT，220 ms。
 * 去掉之后 push/pop 都直接用 lv_screen_load()：
 *   - 切页瞬间完成，不再有"两层同屏渲染 + 合成"的那几帧；
 *   - 屏幕切换动画是唯一会用到 disp->prev_scr 的地方，去掉后也就不必关心
 *     auto_del / del_prev 的生命周期。
 *
 * 返回手势的跟手位移不受影响：ui_gesture 的 spring 直接改顶层 screen 的
 * translate_x，手指滑出屏后再调 ui_router_pop_immediate() 切屏。
 * 按钮按压 / Toast / 弹窗这些交互动画保留（它们不是页面过渡）。
 */

typedef struct {
    lv_obj_t   *scr;
    page_desc_t desc;        /* 按值保存：调用方常传栈上临时量，存指针会变悬垂指针 */
    bool        has_desc;
} route_entry_t;

static route_entry_t s_stack[UI_ROUTER_MAX];
static int s_depth;

extern lv_obj_t *ui_home_create(void);   /* ui_home.cc */

int ui_router_depth(void)
{
    return s_depth;
}

static void entry_exit(route_entry_t *e)
{
    if (e->has_desc && e->desc.on_exit) {
        e->desc.on_exit();
    }
}

static void entry_enter(route_entry_t *e)
{
    if (e->has_desc && e->desc.on_enter) {
        e->desc.on_enter();
    }
}

esp_err_t ui_router_push(const page_desc_t *page)
{
    if (!page || !page->create) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_depth >= UI_ROUTER_MAX) {
        ESP_LOGW(TAG, "router stack full (%d)", UI_ROUTER_MAX);
        return ESP_ERR_NO_MEM;
    }

    lv_obj_t *scr = page->create();
    if (!scr) {
        ESP_LOGE(TAG, "page '%s' create() failed", page->id ? page->id : "?");
        return ESP_FAIL;
    }

    /* 换页 = 音量条失去了它的"焦点页面"，立刻缩回右边缘外（不等自动缩回计时） */
    ui_volume_hide();

    if (s_depth > 0) {
        entry_exit(&s_stack[s_depth - 1]);
        /*
         * 这里**故意不**给旧页加 LV_OBJ_FLAG_HIDDEN：
         *   1) LVGL 只渲染"活动屏幕"，lv_screen_load() 本身就是切换，hide 是多余的；
         *   2) 对 screen 对象调用 flag API 会踩到 LVGL 9.5 的 NULL-parent 路径
         *      （screen 的 parent 是 NULL，lv_obj_mark_layout_as_dirty 不判空）→ 崩溃。
         *      见 ui_router_pop() 里的详细说明。
         */
    }

    s_stack[s_depth].scr      = scr;
    s_stack[s_depth].desc     = *page;    /* 深拷贝描述符本身 */
    s_stack[s_depth].has_desc = true;
    s_depth++;

    /* 旧页仍留在栈里（返回手势要用它做"下一层"）；直接切屏，不产生过渡帧 */
    lv_screen_load(scr);
    entry_enter(&s_stack[s_depth - 1]);
    ui_back_button_update();     /* 新页压栈：刷新全局返回键（见 ui_core.cc） */
    ESP_LOGD(TAG, "push '%s' depth=%d", page->id ? page->id : "?", s_depth);
    return ESP_OK;
}

/*
 * 退栈的公共实现：立即切屏 + 两段式销毁被退掉的那一屏。
 *
 * 不再有"滑出动画"分支：屏幕过渡动画去掉后，ui_router_pop() 与
 * ui_router_pop_immediate() 走同一条路径（两个入口保留，调用点语义不变）。
 */
static esp_err_t router_pop(void)
{
    if (s_depth <= 1) {
        return ESP_ERR_INVALID_STATE;   /* 首页不回退 */
    }

    route_entry_t *top = &s_stack[s_depth - 1];
    entry_exit(top);

    /* 换页 = 音量条失去焦点，立刻缩回（同 push） */
    ui_volume_hide();

    /*
     * 顺序很重要：**先把上一层切为活动屏幕，再销毁顶层**。
     * 反过来先删，等于删掉当前活动屏幕，而显示管线仍持有它的指针 → 崩溃。
     */
    s_depth--;
    route_entry_t *prev = &s_stack[s_depth - 1];

    lv_screen_load(prev->scr);

    /*
     * 两段式销毁（工程规范 F4）：**绝不能在事件回调里同步删屏** ——
     * 返回手势的调用链是 on_released → ui_router_pop，此时 LVGL 事件派发器
     * 仍在遍历该对象树，同步 lv_obj_delete 会 hard fault。
     * 用 lv_obj_delete_async，等派发与切屏都结束后再释放。
     *
     * 另：不要对 prev->scr 调 lv_obj_remove_flag(HIDDEN) —— LVGL 9.5 的
     * lv_obj_remove_flag 在 HIDDEN 分支**无条件**执行
     *     lv_obj_mark_layout_as_dirty(lv_obj_get_parent(obj));
     * 而 screen 的 parent 为 NULL，该函数又不判空，直接空指针解引用。
     * （lv_obj_add_flag 只在"布局定位状态变化"时才走那行，所以 push 侥幸没崩。）
     */
    if (top->scr) {
        lv_obj_delete_async(top->scr);
        top->scr = NULL;
    }

    entry_enter(prev);
    ui_back_button_update();     /* 退栈：刷新全局返回键（见 ui_core.cc） */
    ESP_LOGD(TAG, "pop depth=%d", s_depth);
    return ESP_OK;
}

esp_err_t ui_router_pop(void)
{
    return router_pop();
}

esp_err_t ui_router_pop_immediate(void)
{
    return router_pop();
}

esp_err_t ui_router_reset_to_home(void)
{
    while (s_depth > 1) {
        ui_router_pop();
    }
    return ESP_OK;
}

/* 由 ui_core_init 调用的内部入口：把首页压栈（不触发动画） */
esp_err_t ui_router_init_home(void)
{
    s_depth = 0;
    lv_obj_t *scr = ui_home_create();
    if (!scr) {
        return ESP_FAIL;
    }
    s_stack[0].scr      = scr;
    s_stack[0].has_desc = false;   /* 首页由 ui_home_create 自己管，没有描述符 */
    s_depth = 1;
    lv_screen_load(scr);
    ui_back_button_update();       /* 首页没有上一级：全局返回键隐藏 */
    return ESP_OK;
}

/* 当前栈顶页是否需要全局返回键：栈深 > 1（有上一级可回）且该页没有自带返回钮 */
bool ui_router_top_needs_back(void)
{
    if (s_depth <= 1) {
        return false;
    }
    const route_entry_t *top = &s_stack[s_depth - 1];
    return !(top->has_desc && top->desc.no_back);
}

/* 最深一页的对象（供手势层做跟手位移） */
lv_obj_t *ui_router_top_screen(void)
{
    return (s_depth > 0) ? s_stack[s_depth - 1].scr : NULL;
}

/* 上一层对象（返回手势的视差背景）；无则返回 NULL */
lv_obj_t *ui_router_under_screen(void)
{
    return (s_depth > 1) ? s_stack[s_depth - 2].scr : NULL;
}