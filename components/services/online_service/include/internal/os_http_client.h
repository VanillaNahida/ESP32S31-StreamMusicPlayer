/* 同步 HTTP 请求，自行处理重定向，禁止向第三方转发账号凭证。 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_http_client.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 常量 */
/*
 * 单次 HTTP 超时（ms）。
 *
 * esp_http_client_perform() 里这个值的语义是"两次读到数据之间最多等多久"，
 *   不是"整个请求最多多久" —— 中途一次长空档就让整条请求报 ESP_ERR_HTTP_EAGAIN
 *   （`Connection timed out before data was ready!`）。歌单分页一页 JSON ≈250 KB，
 *   设备又在同时跑 WiFi 音频与蓝牙，15 s 会被偶发打满（真机 2026-10）。
 *   调 30 s；并且 os_account.cc 的分页会重试，两层一起兜。
 */
#define HTTP_TIMEOUT_MS    30000
#define HTTP_BUF           2048
/* 单个 JSON 响应上限（歌单 1000 首 ≈ 300 KB），别让一个坏响应吃光内存 */
#define JSON_MAX_LEN       (1024u * 1024u)
/* 音频上限（防止下到无穷无尽的流）：250 MB */
#define AUDIO_MAX_BYTES    (250u * 1024u * 1024u)
/* 下载缓冲的起步容量：LRC 只有几十字节，不该为了它占几 MB */
#define HTTP_SINK_MIN      (16 * 1024)
/* 拼 base + path 发 GET 用的 URL 缓冲上限（见 net_api_get_ex 的注释） */
#define NET_URL_MAX        4096

/* 响应接收 */

typedef struct {
    char  *buf;
    size_t len;
    size_t cap;              /* 当前已分配的容量（按需增长，不是上限） */
    size_t limit;            /* 单次响应的硬上限（超过就让上层报错） */
    bool   overflow;         /* 因为超限/没内存中止过：给上层一句能看懂的话 */
    char   location[512];    /* 301/302 的 Location：响应头只能从事件里拿
                              * （esp_http_client_get_header() 取的是请求头，
                              *   实测在 perform() 之后取 Location 一直是空的） */
} http_sink_t;

/* 按需扩大接收缓冲以容纳 need 字节。 */
bool sink_reserve(http_sink_t *s, size_t need);

/* esp_http_client 事件回调（抓 Location / 追加 body） */
esp_err_t http_evt(esp_http_client_event_t *e);

/* 请求头 */

/* 拼 "Bearer xxx"（没有 token 时返回空串）。只对我们自己的 API 地址加这个头 ——
 * 绝不能把 token 泄露给 meting 那种第三方代理。 */
const char *net_auth_hdr(void);

/* 打日志用的 URL：砍掉查询串（历史版本把 cookie 放在 ?cookie=… 里）。
 * 返回静态缓冲，只保证"取完立刻用"（HTTP 都在同一个工作线程里跑）。 */
const char *url_for_log(const char *url);

/* 发送原语 */

/* GET 尝试次数包含首次请求。 */
#define HTTP_GET_ATTEMPTS        3
/* 重试退避：线性 250 ms、500 ms（连接刚被掐掉时立刻重连往往再被掐） */
#define HTTP_GET_RETRY_BACKOFF_MS 250
/* 单次已经耗掉这么多毫秒就不再重试 —— 典型是 30 s 读超时，别再叠一个 30 s */
#define HTTP_GET_RETRY_FAST_MS   6000

/*
 * GET 一段数据（JSON / LRC / 封面字节都走这里）。成功时 *out 为 malloc 的缓冲
 * （对文本是 NUL 结尾的字符串；对二进制则按 out_len 给长度，不保证 NUL 语义）。
 * max_len 是这一跳的单次响应上限（防止坏响应吃光内存）。
 *
 * 内部已按 HTTP_GET_ATTEMPTS 自动重试可恢复的失败（见 .cc 的 get_err_retryable）。
 */
esp_err_t http_get_text(const char *url, char **out, size_t *out_len, size_t max_len);

/*
 * 2026-11 新增：带任意一个请求头的 GET / POST（QQ 音乐用）。
 *
 * QQ 音乐的凭证走 `X-QQMusic-Credential: base64(JSON)`（见 docs/qq-provider.md §3.1），
 * 和网易云的 cookie 头是同一个位置、同样的"只对自家 base 发"纪律 —— 所以这里不复制
 * 一套新的 302/重试/收发逻辑，而是把 http_get_text_hdr 里那条路径参数化：
 *   hdr_name/hdr_val 为空 = 不加头（等价于 http_get_text）；
 *   verb = HTTP_VERB_POST 时发 POST（无 body，参数全在查询串里，服务端就是这个契约）。
 *
 * 返回语义与 http_get_text 完全一致（*out 为调用方 free 的缓冲，含重试）。
 */
typedef enum {
    HTTP_VERB_GET  = 0,
    HTTP_VERB_POST = 1,
} http_verb_t;

/*
 * 最多两个自定义头：QQ 音乐的凭证要成对发
 *   X-QQMusic-Credential: base64(JSON)
 *   X-QQMusic-Credential-Encoding: base64      ← 少了它服务端不会解码
 * 两个都为空名时等价于"不加头"。
 */
esp_err_t http_request_ext(http_verb_t verb, const char *url,
                           const char *hdr1_name, const char *hdr1_val,
                           const char *hdr2_name, const char *hdr2_val,
                           char **out, size_t *out_len, size_t max_len);

/*
 * 同 http_get_text，但显式指定最多发几次（attempts >= 1）。
 * 封面那种"两种协议方案各试一次"的调用点用它把总请求数压住
 * （默认 3 次 × 2 种方案 = 6 次，会把起播拖慢好几秒）。
 */
esp_err_t http_get_text_ex(const char *url, char **out, size_t *out_len, size_t max_len,
                           int attempts);

/* 仅向自建 API 发送 X-Netease-Cookie。空凭证时省略，重定向到第三方时禁止转发。 */
esp_err_t http_get_text_hdr(const char *url, const char *cookie, char **out, size_t *out_len,
                            size_t max_len);
esp_err_t http_get_text_hdr_ex(const char *url, const char *cookie, char **out, size_t *out_len,
                               size_t max_len, int attempts);

/*
 * 下载二进制到文件。自动跟随 302；成功条件是 HTTP 200 且落盘字节数 >= min_size。
 * 返回时把真实内容的前 16 字节放到 sniff（用于判断容器格式）。
 */
esp_err_t http_download(const char *url, const char *dest, size_t min_size,
                        uint8_t sniff[16]);

/* 重定向工具 */

/*
 * 把 Location 解析成"下一跳的完整 URL"：
 *   - 绝对 URL（不是 '/' 开头）→ 原样；
 *   - 相对路径（'/' 开头）→ 用 cur 的 scheme://host 前缀拼回去。
 * 结果写进 out（cap 字节，NUL 结尾）。四条 302 路径共用这一份实现
 * （原 517–534 / 640–656 各一份，逐字等价）。
 */
void os_http_join_location(const char *cur, const char *loc, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
