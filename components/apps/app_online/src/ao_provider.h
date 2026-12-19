/* 在线音乐 APP 的音源选择（网易云 / QQ 音乐） */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AO_PROV_NETEASE = 0,
    AO_PROV_QQ      = 1,
} ao_prov_t;

/* 建页前设置（page_netease() / page_qqmusic() 的第一句） */
void ao_provider_set(int p);
int  ao_provider(void);
bool ao_is_qq(void);

/* 文案：标题 / 桌面名 / 账号名 / 扫码提示（两家措辞不同，见实现） */
const char *ao_provider_title(void);
const char *ao_provider_account_name(void);
const char *ao_provider_scan_hint(void);
const char *ao_provider_scan_status(void);

/* 当前音源的登录态与昵称（把 online_netease_* / online_qq_* 收敛成一处判断） */
bool        ao_logged_in(void);
const char *ao_nickname(void);
/* 重新读一次持久化的登录态（网易云要等 SD；QQ 是 NVS，恒可用） */
void        ao_login_state_reload(void);
/* 清掉当前音源在 NVS 里的昵称（退出登录 / 换账号时） */
void        ao_nickname_clear(void);

#ifdef __cplusplus
}
#endif
