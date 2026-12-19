# ESP32-S31 流媒体音乐播放器

基于 ESP32-S31 单芯片的触摸屏流媒体音乐播放器，使用 C/C++、ESP-IDF 6.1 与 LVGL 9.5 构建。

- 目标硬件：ESP32-S31-Korvo-1 V1.1（ESP32-S31-WROOM-3）
- 联网、经典蓝牙、UI、解码、重采样全部运行在同一颗芯片上，无协处理器，不使用 ESP-Hosted
- UI 为手写 LVGL 9 组件，暗色卡片风格，横屏 800 x 480

> 本项目面向特定开发板。LCD 时序、Codec 引脚、功放使能与按键均来自 `esp_board_manager` 的 `esp32_s31_korvo_1` 配置；换板需要修改板级配置与 `components/bsp/`。

## 功能

- 从 microSD 播放本地音乐，支持曲目标签、专辑封面、LRC 歌词和频谱显示。
- 通过自建 API 使用网易云和 QQ 音乐，支持扫码登录、歌单、搜索和收藏。
- 在板载 ES8389 扬声器、蓝牙 A2DP 和 USB Audio 声卡之间切换。
- 浏览图片，使用相机预览和拍照，通过拼音或讯飞语音输入文字。

## 开发入口

首次构建先看[构建与烧录](docs/getting-started.md)，准备解码库和输入法依赖，并按实物选择 16 MiB 或 32 MiB Flash 分区。已有环境在项目根目录运行：

```powershell
& .\tools\idf.ps1 build
```

- [开发文档目录](docs/README.md)涵盖启动、任务、音频、在线服务、界面、字体和串口。
- [高采样率 FLAC 重构清单](docs/refactor/audio-hires-todo.md)记录计划和验收范围。
- [工程约定](AGENTS.md)规定 Google C++ 风格、注释要求和硬件约束。

## 致谢

LVGL、esp_board_manager、esp_lvgl_adapter、esp_asrc、esp-dsp、esp_bt_audio、lvgl_pinyin_ime、NeteaseCloudMusicApi（增强版）；字体来自 DreamHanSansSC 与文泉驿微米黑。

## 反馈

问题请提交 [Issue](https://github.com/VanillaNahida/ESP32S31-StreamMusicPlayer/issues)，并附上构建日志与串口日志的关键片段。

本仓库转载、二次分发或商用前请联系作者。在线音乐功能依赖第三方 API，仅供个人学习研究。
