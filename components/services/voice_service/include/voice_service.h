/* 语音输入服务，管理录音和识别会话。 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "lvgl.h"

/*
 * 组件的公开语音头。voice_service_voice() 要返回 lv_pinyin_ime_voice_t*，
 * 所以这里必须带上它 —— 少了这一行，下面那个声明会在每个包含本头的组件里
 * 报 "'lv_pinyin_ime_voice_t' does not name a type"（实测连 app_settings 之外
 * 三个组件一起挂）。
 */
#include "lvgl_pinyin_ime/lv_pinyin_ime_voice.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 语音功能是否编进来了（CONFIG_LV_PINYIN_IME_VOICE_ENABLE）。 */
bool voice_service_available(void);

/** 建信号量、检查密钥；不连网、不开麦（那些在真正开始识别时按需做）。幂等。 */
esp_err_t voice_service_init(void);

/** 把语音能力接到这把键盘上（幂等；同一把键盘重复调不会建第二个会话）。 */
void voice_service_attach_ime(lv_obj_t *ime);

/**
 * 取最近一次 attach 的那把键盘（没接过返回 NULL）。
 *
 * 给"设置 → 麦克风测试"用：那一页的电平条与 8 秒录音要通过
 * lv_pinyin_ime_voice_get_level() / lv_pinyin_ime_voice_monitor() 操作组件，
 * 而这两个 API 以键盘对象为入口（和键盘上的语音键同一个入口）。
 */
lv_obj_t *voice_service_ime(void);

/**
 * 取当前的语音会话句柄（没接过返回 NULL）。
 *
 * 注意区分两者：面向会话的 API（state / stop / cancel / error …）要的是这个
 *   句柄，而面向键盘的 API（attach / get_level / monitor / key_pressed …）要的是
 *   上面的 lv_obj_t*。混用会在编译期报 "cannot convert lv_obj_t* to
 *   lv_pinyin_ime_voice_t*" —— 那一页第一版就是这么挂的。
 */
lv_pinyin_ime_voice_t *voice_service_voice(void);

/* ES8389 开麦会重置 ADC 增益，打开后再应用设置。 */

/** 当前麦克风增益（dB）。没设过就是默认值（30.5 dB）。 */
float voice_service_mic_gain_db(void);

/**
 * 设置麦克风增益（dB）：会吸附到最近的硬件档位，立即写进已打开的 ADC，并存 NVS。
 * 传 0 表示关掉增益。返回 ESP_OK 表示"已按档位设置"；写 NVS 失败也返回 ESP_OK
 * （只是下次开机会回到旧值），硬件写失败会打 WARN 并退化到软件增益。
 */
esp_err_t voice_service_set_mic_gain_db(float db);

/**
 * 取可选的硬件档位表（升序）。返回档位个数，`*steps` 指向静态数组（别 free）。
 * UI 用它做 ± 步进，这样显示值和驱动实际取到的值永远一致。
 */
int voice_service_mic_gain_steps(const float **steps);

#ifdef __cplusplus
}
#endif
