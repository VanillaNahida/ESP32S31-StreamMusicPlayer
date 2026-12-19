# 音频链路

[文档首页](README.md) · [串口字段](serial-commands.md) · [高采样率重构计划](refactor/audio-hires-todo.md)

## 一首歌的生命周期

```text
本地文件 ──────────────────┐
在线 URL → HTTP 压缩数据缓冲 ─┴→ espaudiocore → PCM 环形缓冲
                                               ↓
                                 out_task → 格式转换 → 输出路由
```

1. [播放入口](../components/services/audio_service/audio_service.cc) 接受文件路径或 URL。在线请求在锁外建连和探测容器，启动前核对请求序号。较早的请求不能覆盖后来的切歌操作。
2. [解码会话](../components/services/audio_service/audio_engine.cc) 将解码结果写入 PCM 环形缓冲。源位深用于展示，进入缓冲的是 16 bit PCM，采样率仍为源采样率。
3. [输出任务](../components/services/audio_service/audio_output.cc) 等待数据，核对会话代次和播放状态，准备 PCM，再交给当前输出。暂停期间保留缓冲内容。
4. 解码结束后，输出任务继续消费剩余数据。确认当前代次已结束且取不到数据后，调用 `audio_engine_output_drained`。应用层的[常驻定时器](../components/apps/app_music/music_tick.cc)负责循环和切歌。

## 缓冲与时间轴

[容量与格式常量](../components/services/audio_service/audio_internal.h)对应两个不同的数据阶段。

| 缓冲 | 容量 | 数据 |
| --- | --- | --- |
| HTTP 输入 | 4 MiB | 压缩音频。下载进度可超前于播放进度 |
| PCM 环形缓冲 | 64 KiB | 解码后的采样帧。双声道 16 bit 时，48 kHz 约 341 ms，96 kHz 约 171 ms |

输出层统一为 48 kHz、16 bit、双声道。每帧 4 字节，每毫秒 192 字节。进度为定位基准加上输出字节数除以 192。静音路由同样推进进度。该计数表示输出层消费量，无法证明外设已经发声。

## 采样率转换

| 输入 | 当前输出层行为 |
| --- | --- |
| 48 kHz 双声道 | 直接传递 PCM |
| 44.1 kHz 双声道 | 默认 AUTO 策略可用硬件 ASRC 转为 48 kHz |
| 96 kHz 双声道 | 当前 S31 组件的硬件能力表不含 96 kHz，AUTO 使用软件转换 |
| 单声道 | 输出层将声道扩展至双声道，按需要同时转换采样率 |

当前组件的硬件采样率集合为 8、16、24、32、44.1、48 kHz，限 16 bit、单声道或双声道。版本更新时核对本地 `managed_components/espressif__esp_asrc/hw/caps/esp32s31/asrc_caps_check.c`。

`asrc_open` 按输入及输出长度限制硬件分片，每侧最多 4080 字节，输出预留 16 帧补偿。软件路径按 512 帧分片，释放预留的内部 DMA 池。当前打开失败时仍有软件重试分支，菜单的 `HW_ONLY` 选项不能单独保证全程硬件处理。

## 输出设备

| 路由 | 实现 |
| --- | --- |
| 扬声器 | [板载音频](../components/bsp/bsp_audio.cc) 使用 ES8389 的 TDM 配置，由输出层调用 `esp_codec_dev_write` |
| 蓝牙 | [发送任务](../components/services/bt_service/bts_feed.cc) 从 PCM 字节流取完整帧，按协商参数[编码 SBC](../components/services/bt_service/bts_audio.cc)。协商为 44.1 kHz 时另做一次 48 → 44.1 kHz 软件转换 |
| USB | [USB Host 服务](../components/services/usb_audio_service/usb_audio_service.cc) 将事件泵与设备操作分到两个任务。选择支持 48 kHz 双声道的接口，位深顺序为 24、16、32 bit。扩宽样本不会恢复源文件精度 |
| 静音 | 消费数据并更新进度，跳过外设写入 |

蓝牙绝对音量可用时由 AVRCP 调节，否则输出层缩放 PCM。USB 写入返回 `ESP_ERR_INVALID_STATE` 时当前块转给扬声器并更新路由，其他写入错误丢弃当前块。

## 定位与并发

[定位逻辑](../components/services/audio_service/audio_seek.cc)先检查活动会话。本地文件由解码库定位，成功后清空旧 PCM 并重设进度。在线流只对已知码率的 MP3 和 AAC 开放定位，以 `毫秒 × bps / 8000` 估算 Range 起点。重开失败时尝试恢复到之前的位置。可变码率下估算位置与实际落点可能不同。

当前 `out_task` 在锁外取出缓冲项，持 `audio_core_lock` 核对代次、处理格式和准备数据，解锁后写设备，最后归还缓冲项。直通指针受缓冲项生命周期约束，转换结果由输出任务暂存。该持锁范围与 [AGENTS.md](../AGENTS.md) 的目标约束有差异，待办已单列核对项。
