# 构建与烧录

[文档首页](README.md) · [字体与词库](font-partition.md)

目标板为 ESP32-S31-Korvo-1，使用 ESP-IDF 6.1、预览目标 `esp32s31` 和 LVGL 9.5。以下命令在项目根目录的 PowerShell 中执行。先确认[构建脚本](../tools/idf.ps1)里的 EIM 配置路径与本机安装一致。

## 准备源码

| 相对项目根目录的位置 | 所需内容 |
| --- | --- |
| `libs/espaudiocore/` | 本项目适配的解码组件，包含 CMakeLists.txt 和 PCM 环形缓冲输出接口。需单独准备 |
| `../lvgl_pinyin_ime/` | [拼音输入法](https://github.com/VanillaNahida/lvgl_pinyin_ime)，含 `src/third_party/libgooglepinyin` |
| `../lvgl_pinyin_ime/data/dict/dict_pinyin.dat` | 首次写入系统词库时使用 |

[根 CMake](../CMakeLists.txt) 注册 libgooglepinyin，[组件清单](../main/idf_component.yml) 通过 `override_path` 引入输入法。两处须指向同一份源码。组件版本见 [dependencies.lock](../dependencies.lock)。

## 首次配置

```powershell
& .\tools\idf.ps1 --preview set-target esp32s31
& .\tools\idf.ps1 bmgr -b esp32_s31_korvo_1
& .\tools\idf.ps1 menuconfig
```

已有正确目标和板级配置的工作区直接构建。切换目标会重新生成配置。板级代码位于 `components/gen_bmgr_codes/`。

在 menuconfig 中同时检查 Serial flasher config 的 Flash size 和 Partition Table 的 Custom partition table CSV filename。按板上实际 Flash 容量选择，两份布局均为单应用槽。

| Flash | 分区文件 | mainapp 大小 |
| --- | --- | --- |
| 16 MiB | [partitions.csv](../partitions.csv) | 9.5625 MiB |
| 32 MiB | [partitions_32mb.csv](../partitions_32mb.csv) | 25.5625 MiB |

项目默认表为 16 MiB。已有工作区可在 `sdkconfig` 中选用 32 MiB。更换分区表或修改布局后先运行 `& .\tools\idf.ps1 fullclean`，再重新构建。

## 构建并检查镜像

```powershell
& .\tools\idf.ps1 build
Select-String -Path sdkconfig -Pattern '^CONFIG_(IDF_TARGET|ESPTOOLPY_FLASHSIZE|PARTITION_TABLE_CUSTOM_FILENAME)='
Get-Content build/flash_args
```

核对目标、容量、分区表和写入地址。两份布局都将 `fonts.bin` 放在 `0x3B0000`，将 `esp32s31_stream_music_player.bin` 放在 `0x670000`。

## 写入设备

将 `COMx` 换为实际串口。首次使用或更新词库时，按[词库写入步骤](font-partition.md#写入拼音词库)单独写入 `dict`。常规烧录已包含分区表、应用和字体。

```powershell
$env:ESPBAUD = '921600'
& .\tools\idf.ps1 -p COMx flash monitor
```

串口控制台为 115200 波特。烧录速度通过 `ESPBAUD` 设置，保留 monitor 的控制台速率。看到 `music>` 后可运行 [串口命令](serial-commands.md)。
