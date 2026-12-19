# ESP32-S31 播放器开发文档

| 要做的事 | 从这里开始 |
| --- | --- |
| 从源码生成固件，选择 16 或 32 MiB 分区 | [构建与烧录](getting-started.md) |
| 调整启动顺序、任务或内存分配 | [启动与任务](architecture.md) |
| 修改解码、音量、定位、蓝牙或 USB 输出 | [音频链路](audio-stack.md) |
| 接入网易云或 QQ 音乐，处理歌单和账号 | [在线音乐](online-music.md) |
| 添加页面，修改图库、相机或输入法交互 | [界面与媒体](ui-media.md) |
| 更新中文、日文字形或拼音词库 | [字体与词库](font-partition.md) |
| 查看曲目、播放状态和刷新率 | [串口命令](serial-commands.md) |

## 进行中的工作

[高采样率 FLAC 重构清单](refactor/audio-hires-todo.md) 记录候选方案和未完成的验证。当前播放路径以[音频链路](audio-stack.md)为准。

## 维护约定

- C++ 代码遵守 [Google C++ Style Guide](https://google.github.io/styleguide/cppguide.html)。提交前检查[项目约定](../AGENTS.md)。
- 改动行为时同步修改对应主题，链接到源文件或符号。完成的计划只将最终行为写回实现文档。
- 本地硬件资料位于 `docs/pdf/` 和 `docs/ESP32-S31-Korvo-1_20260813/`，不随 Git 仓库分发。
