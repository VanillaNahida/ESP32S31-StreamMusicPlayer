/* 自建 API 的认证请求。 */
#include "internal/os_api.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"

#include "internal/os_http_client.h"
#include "internal/os_login.h"
#include "internal/os_state.h"
#include "online_service.h"

static const char *TAG = "online";

esp_err_t os_net_api_get_ex(const char *path, bool with_cookie, char **out_json)
{
    if (!path || !path[0] || !out_json) {
        return ESP_ERR_INVALID_ARG;
    }
    *out_json = NULL;

    /* static 而不是栈上：base(≤96) + path(≤200) 再加上别处拼的参数，工作线程栈不大 */
    static EXT_RAM_BSS_ATTR char url[NET_URL_MAX];
    const int n = snprintf(url, sizeof(url), "%s%s", online_netease_api_base(), path);
    if (n <= 0 || n >= (int)sizeof(url)) {
        return ESP_ERR_INVALID_SIZE;
    }

    const char *ck = NULL;
    if (with_cookie) {
        /*
         * 发账号类请求前再确认一次登录态：cookie 现在存 NVS，若内存尚未加载
         *   而 NVS 里已有凭证（或刚在别处写入），先补读一次；没有才按游客发。
         *   服务端"没有 MUSIC_U 就按游客返回"，不会报错，所以这里要兜住。
         */
        online_netease_cookie_reload();
        ck = online_netease_cookie();
        if (!ck[0]) {
            ck = NULL;                 /* 未登录：不发这个头（服务端按游客处理） */
        }
    }

    size_t len = 0;
    const esp_err_t err = http_get_text_hdr(url, ck, out_json, &len, NET_JSON_MAX);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "netease GET %s failed: %s", path, esp_err_to_name(err));
    }
    return err;
}

esp_err_t os_net_api_get(const char *path, char **out_json)
{
    return os_net_api_get_ex(path, false, out_json);
}