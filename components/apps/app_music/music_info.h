/* "歌曲信息"弹窗（播放器页控制排最左边那个 ⓘ 按钮） */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void music_info_open(void);
void music_info_close(void);

/* 页面销毁时调：把弹窗收掉（它不归页面所有，不关就会跟着用户跑到别的页面去） */
void music_info_on_page_delete(void);

#ifdef __cplusplus
}
#endif
