# 串口命令

[文档首页](README.md) · [命令注册与字段定义](../main/console_cmds.cc)

在项目根目录运行 `& .\tools\idf.ps1 -p COMx monitor`，将 `COMx` 替换为板子的串口。控制台速率为 115200。在 `music>` 提示符后输入命令。

| 示例 | 返回内容 |
| --- | --- |
| `help` | 当前注册的命令和参数提示 |
| `songscan /sdcard/Music` | 递归列出音频文件。省略目录时从 `/sdcard` 开始，深度 0 至 6 |
| `songinfo "/sdcard/Music/Test Track.flac"` | 单个本地文件的容器、音频参数和标签。路径含空格时加双引号 |
| `playstat` | 当前播放状态、源格式、进度和可定位性 |
| `fps` | 缓存的刷新率、刷新周期和模式。静态页面允许为 0 |

`songscan` 的列顺序为容器、采样率、位深、声道、时长（ms）、码率（bps）、大小（字节）、路径，列之间用制表符分隔。

## 播放快照

| 字段 | 含义 |
| --- | --- |
| `playing` / `output_active` | 播放状态 / 当前会话是否已消费 PCM，包含静音路由 |
| `source_ok` / `source_rate` / `source_channels` / `source_bits` | 解码器能否提供源格式及其参数 |
| `position_ms` / `bitrate_bps` | 播放时间轴 / 音频码率 |
| `seek_supported` / `seek_landing_ms` | 是否允许定位 / 可用时显示实际落点 |
| `stream_progress_pct` / `stream_speed_kbps` | 在线下载百分比 / 每秒千比特，数据可用时显示 |

## 周期日志

[输出任务](../components/services/audio_service/audio_output.cc)在播放期间按约 5 秒窗口打印 `play stats`。这是自动日志，手动命令写作 `playstat`。

- `产 / 墙` 比较本窗口消费的音频时长与经过的时间。`wait` 累计等待 PCM 的时间，`gap max` 是相邻输出的最大间隔。
- `asrc` 统计转换耗时，括号中的 `cpu` 由核心周期差换算，包含抢占时间。`asrc-hw`、`asrc-sw` 是输出层根据参数推断的路径。
- `ring free` 是采样时的空闲字节数。`mem int`、`dma`、`psram` 以 KiB 显示，`max` 表示该类内存的最大连续可分配块。
