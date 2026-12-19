/* 串口诊断命令（实现见 console_cmds.cc） */
#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 注册命令并启动 REPL（与日志共用 console UART）。在 app_main 末尾调一次即可 */
esp_err_t console_cmds_init(void);

#ifdef __cplusplus
}
#endif
