# 在线音乐

[文档首页](README.md) · [播放链路](audio-stack.md)

网易云和 QQ 音乐共用 [app_online](../components/apps/app_online/src/) 页面和 [online_service](../components/services/online_service/include/online_service.h) 接口。服务器需要提供设备调用的 API，QQ 音乐另需同一根地址下的 `/qq` 路由。

## 配置与账号

在 `& .\tools\idf.ps1 menuconfig` 的 Online music account 菜单中配置[编译默认值](../main/Kconfig.projbuild)。

| 配置项 | 用途 |
| --- | --- |
| `ONLINE_NETEASE_API_BASE` | 设备可访问的服务根地址。运行时 [NVS 覆盖值](../components/services/online_service/os_account.cc)优先 |
| `ONLINE_NETEASE_API_TOKEN` | 服务访问密钥，配置后使用 Bearer 鉴权 |
| `ONLINE_NETEASE_CK_FILE` | 可选网易云凭证文件，路径相对项目根目录。扫码保存的 NVS 凭证优先 |

| 平台 | 扫码流程 | 账号请求头 | 取流接口 |
| --- | --- | --- | --- |
| [网易云](../components/services/online_service/os_login.cc) | 取得 key，创建二维码，轮询扫码状态 | `X-Netease-Cookie` | `/song/url/v1` |
| [QQ 音乐](../components/services/online_service/os_qq_data.cc) | 请求 `/qq/login/qrcode/qq`，用 identifier 轮询状态 | `X-QQMusic-Credential` | `/qq/song/{mid}/play_url` |

账号凭证分别保存在 NVS。[HTTP 客户端](../components/services/online_service/os_http_client.cc)按服务地址附加鉴权头。重定向到第三方不得转发账号凭证。不要提交密钥、内置凭证、带令牌的 URL 或包含这些数据的固件。

## 从列表到播放

1. [工作任务](../components/apps/app_online/src/ao_work.cc)接收请求，完成后发布结果类型。界面由 [ao_result](../components/apps/app_online/src/ao_result.cc) 分发结果。分页列表只需歌曲标识和展示数据。
2. 选曲后，[播放准备任务](../components/apps/app_music/music_online.cc)复制曲目信息，通过 `online_song_stream_info` 获取地址和时长。
3. [容器判断](../components/apps/app_music/music_logic.cc)根据路径识别 M4A、MP4、OGG、OGA 和 Opus。这些格式先下载再按文件播放，其余地址可交给流式入口。QQ 取流失败时直接报告结果，网易云可尝试下载路径。
4. [播放服务](../components/services/audio_service/audio_service.cc)对可转换的 HTTPS 音频地址先尝试明文 HTTP，再按请求状态决定是否重试原地址。媒体传输可能是明文，部署时应考虑这一点。

## 缓存

[路径定义](../components/services/online_service/include/internal/os_state.h)将本地数据集中在 `/sdcard/online`。歌单记录使用 `pl_*.bin`，下载的音频位于 `audio/`。封面与歌词由[媒体缓存](../components/services/online_service/os_media_cache.cc)管理。调整歌单字段时同步检查[磁盘记录格式](../components/services/online_service/include/internal/os_pl_format.h)和版本。
