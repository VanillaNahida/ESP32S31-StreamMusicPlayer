/* 结果分发与 200 ms 轮询 */
#pragma once

#include "lvgl.h"

/* 建 200 ms 轮询定时器（page_online() 末尾调） */
void ao_result_poll_start(void);
/* 删轮询定时器（online_on_delete() 开头调） */
void ao_result_poll_stop(void);
/* 定时器本体（由 ao_result_poll_start 挂上） */
void ao_result_poll_cb(lv_timer_t *t);
