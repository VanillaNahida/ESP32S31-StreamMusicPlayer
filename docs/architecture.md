# 启动与任务

[文档首页](README.md) · [启动入口](../main/main.cc)

## 启动顺序

| 阶段 | 主要操作 | 后续依赖 |
| --- | --- | --- |
| 板级与播放 | `bsp_init`、后台解码启动图、`play_state_init`、板载音频和播放服务初始化 | 播放服务读取已保存的状态，输出层预留 DMA 空间 |
| 显示 | 初始化 LVGL 适配器，注册显示与触摸，启动适配器，显示早期启动页 | [启动页](../main/splash.cc) 在创建文本前初始化字体 |
| 数据服务 | 尝试挂载 SD 卡，初始化 USB 音频、存储和在线服务 | 存储服务持续管理卡状态 |
| 桌面 | 注册应用，在适配器锁内初始化 `ui_core`，启动浮层接替早期页面 | 页面和音量控件就绪后绑定实体按键 |
| 后台服务 | 启动 `radio_init_task`，主任务继续初始化串口和语音 | 无线任务按顺序初始化 Wi-Fi 和蓝牙，结束时通知启动页淡出 |

启动页消失只表示无线初始化流程结束。连接状态由 [Wi-Fi 服务](../components/services/wifi_service/wifi_service.cc) 和 [蓝牙服务](../components/services/bt_service/bt_service.cc) 分别提供。

## 数据归属

| 数据 | 持有方 | 交接方式 |
| --- | --- | --- |
| 页面对象与定时器 | [ui_core](../components/ui_core/) 和应用视图 | 在 LVGL 任务更新。其他任务访问 LVGL 时须持适配器锁 |
| 音量、曲目、进度 | [play_state](../components/services/play_state/) | 内存状态供播放逻辑读取，延迟写入 NVS |
| 音频会话和 PCM | [audio_service](../components/services/audio_service/) | 会话代次区分切歌前后的数据，环形缓冲连接解码与输出 |
| 本地媒体 | [storage_service](../components/services/storage_service/storage_service.cc) | 轮询挂载状态，卡状态或曲库变化后页面刷新索引 |
| 网络请求 | [在线工作任务](../components/apps/app_online/src/ao_work.cc) | 队列接收请求，写完结果后发布类型，界面轮询消费 |

## 内存与任务栈

- 大块 PCM、图片、网络响应优先放 PSRAM。静态纯数据可用 `EXT_RAM_BSS_ATTR`。需要在 Flash 缓存关闭期间访问的数据保留在内部 RAM。
- 写 NVS 或 Flash 的任务使用内部栈。仅处理采集、图片或 SD 文件的任务可使用 `xTaskCreatePinnedToCoreWithCaps` 分配外部栈，退出时配对调用 `vTaskDeleteWithCaps`。
- 内部 DMA 空间供硬件转换、SD 和 TLS 等使用。[默认配置](../sdkconfig.defaults)预留 48 KiB。评估分配需求时同时看可用总量和最大连续块。
- 修改外部 BSS 配置后回归 Wi-Fi 连接和扫描、A2DP 连续播放及 NVS 写入。
