# 字体与词库

[文档首页](README.md) · [构建与烧录](getting-started.md)

[16 MiB](../partitions.csv) 和 [32 MiB](../partitions_32mb.csv) 布局使用相同的数据分区。显示文字和查询拼音各自使用独立的数据。

| 分区 | 偏移 | 容量 | 内容 | 更新方式 |
| --- | --- | --- | --- | --- |
| `dict` | `0x22000` | `0x38E000` 字节 | 拼音系统词库 `dict_pinyin.dat` | 首次部署和词库更新时单独写入 |
| `fonts` | `0x3B0000` | `0x2C0000` 字节 | 五套字形打包的 `fonts.bin` | 随项目 `flash` 写入 |

## 更新显示字体

[字体组件](../components/ui_font/CMakeLists.txt)只将 `ui_font.c` 编入应用。五份字形 C 文件作为[打包器](../tools/font/pack_fonts.py)的输入，产物为 `build/fonts.bin`。修改字形后执行常规构建。CMake 根据 `CONFIG_LV_FONT_FMT_TXT_LARGE` 选择描述符布局，运行打包自检并核对分区容量。

[加载器](../components/ui_font/ui_font.c)映射 `fonts`，校验 UIFP 版本、字形描述符大小、CRC 和字体表，随后建立回退链。

```text
ui_font_title22 → ui_font_text → jp1 → jp2 → dict16
       sc22            sc16
```

带文字的控件在 `ui_font_init()` 完成后创建。运行期间保留映射。修改描述符布局时须同时更新应用和字体镜像。

## 写入拼音词库

先用本项目的 `flash` 写入分区表，再退出串口监视器。在已激活 ESP-IDF 6.1 的 PowerShell 中从项目根目录执行，替换实际串口。

```powershell
& ..\lvgl_pinyin_ime\tools\flash_dict.ps1 -Project $PWD.Path -Port COMx -Dict
```

输入法脚本使用 `IDF_PATH` 下的 parttool，按分区名写入 `data/dict/dict_pinyin.dat`。显式传入 `-Dict`，本项目的 `fonts` 由自己的构建流程维护。
