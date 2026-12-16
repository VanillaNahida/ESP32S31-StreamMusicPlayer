# 字体分区（fonts）与 mmap 加载

> UI 和拼音输入法共用 `fonts` 分区的五段位图字体，运行时用
> `esp_partition_mmap()` 直接映射。**从旧版升级时，请用完整的
> `flash` 同时更新 app 和 fonts.bin**，两者的字形描述符布局要一致。

## 1. 为什么把字体搬出 app

字体是**只读、按字形随机访问**的数据，却占了 app 里一大块常量：

| 字体 | 字符集 | 字号/bpp | 位图 | 段大小 |
| --- | --- | --- | ---: | ---: |
| `sc16` | GB2312 + ASCII + LVGL 图标 | 16 px / 4 bpp | 901,026 B | 975,690 B |
| `sc22` | GB2312 第一级 + 符号 + ASCII | 22 px / 4 bpp | 963,848 B | 1,008,352 B |
| `jp1` | JIS 第 1 水準 + 日文记号 | 16 px / 4 bpp | 3,331 B | 3,859 B |
| `jp2` | JIS 第 2 水準 + IME 扩展字和符号 | 16 px / 2 bpp | 23,797 B | 27,713 B |
| `dict16` | 词典生僻字 + `extra_chars.txt` | 16 px / 2 bpp | 606,309 B | 702,189 B |
| **合计（含镜像头、目录与对齐）** | | | 2,498,311 B | **2,718,157 B** |

### 拼音输入法如何复用字体

`main.cc` 在 `ui_core_init()` 之后、首次创建键盘之前调用
`lv_pinyin_ime_set_fonts(UI_FONT_TEXT, UI_FONT_TEXT)`。候选栏和键帽都沿用
16 px 正文。IME 收到指针后跳过默认加载，键盘和 UI 共享同一条 fallback 链。

仅传入指针仍会让组件的备用加载器引用内嵌的 16/20 px 数组。构建时选
`CONFIG_LV_PINYIN_IME_FONT_SRC_PARTITION=y`，让组件从源文件列表中排除这两份字体。
组件的分区加载器要求 `CONFIG_LV_USE_FS_MEMFS=y` 和有效盘符
（`CONFIG_LV_FS_MEMFS_LETTER=77`，即 M）。保留其默认分区名 `font`，
无需创建该分区。项目的 `fonts` 使用 UIFP 格式，仅由 `ui_font.c` 加载。

本次合并保留了原有 16 px 字形，另补 372 个扩展词库用字和 7 个符号。
比对两套 IME 字体的 17,639 个码位，均可在正文链中找到。

> 为什么不用 LVGL 自带的 `lv_binfont_create_from_buffer()`？
> 那个加载器会把整个 .bin **解析并复制到堆**（`glyph_bitmap`、`glyph_dsc`、
> `cmaps` 全 malloc），花 ~2.7 MB PSRAM 和几百毫秒，与“mmap 直接用”相反。
> 本工程自己接 `lv_font_fmt_txt_dsc_t` 的指针，见第 5 节。

## 2. 分区布局

`partitions.csv`（16 MB flash）：

```
nvs        0x9000    0x6000
otadata    0xf000    0x2000
phy_init   0x11000   0x1000
coredump   0x12000   0x10000
dict       0x22000   0x38E000   拼音词库（3.72 MB）
fonts      0x3B0000  0x2C0000   UI 字体镜像（2.75 MB）
mainapp    0x670000  0x990000   app（9.56 MB）
```

- `fonts` 是 **data 类型、子类型 0x41** 的自定义分区，内容是裸 blob，
  没有文件系统，不需要挂载；
- app 起点 `0x670000` 是 64 KB 对齐；`0x3B0000 + 0x2C0000 = 0x670000`，
  `0x670000 + 0x990000 = 0x1000000`，无空洞；
- fonts 镜像 2,718,157 B，分区 2,883,584 B，余 **165,427 B**。
- 合并时 app 从 10,021,152 B 降至 6,612,288 B，分区 10,027,008 B，余 **3,414,720 B**（34%）。

改 `partitions.csv` 后必须 `idf.py fullclean` 重编并重烧分区表。

## 3. 数据流

```
assets/fonts/*.ttf
   │  tools/font/gen_subset.py      切字符集
   ▼
DreamHanSansSC-W17-{subset,jp1,jp2,dict,lv1}.ttf
   │  tools/font/gen_lvgl_font.py   调 lv_font_conv --format lvgl
   ▼
components/ui_font/ui_font_{sc16,sc22,jp1_16,jp2_16,dict16}.c   ← 生成物，保留作打包输入
   │  tools/font/pack_fonts.py      抽数组 + 按 LVGL 结构重排
   ▼
build/fonts.bin                      ← 构建时自动生成（不签入仓库）
   │  esptool_py_flash_to_partition(flash "fonts" ...)
   ▼
fonts 分区（0x3B0000）
   │  esp_partition_mmap(ESP_PARTITION_MMAP_DATA)
   ▼
ui_font.c 接 lv_font_fmt_txt_dsc_t / lv_font_fmt_txt_cmap_t
   ▼
ui_font_text / ui_font_title22（fallback 链）
```

**生成**（改了字符集/字号/bpp 时）

日常构建使用已提交的五个字体源文件。重新切子集时，先在输入法仓库按实际
词库生成 `generated/charset_full.txt`。使用扩展词库时要让组件的
`tools/gen_charset.py` 读取对应的合并词表和有效字符表。也可以给下方
`gen_subset.py` 传入 `--ime-charset <路径>` 指定每行一个字符的 UTF-8 字表。

```powershell
tools\font\venv\Scripts\python.exe tools\font\gen_subset.py
python tools\font\gen_lvgl_font.py
python tools\font\pack_fonts.py --verify
```

日常改完 .c 直接 `idf.py build` 即可：CMake 自定义命令发现 .c/脚本/sdkconfig
有变化会重打 `build/fonts.bin`，并作为 `flash` 目标的一部分写到 `fonts` 分区。

> `pack_fonts.py` 只用标准库，不需要 `tools/font/venv`；`gen_subset.py`
> 需要 fontTools，必须用 venv。

## 4. 镜像格式（UIFP v1）

所有整数小端。偏移都相对各自段的起点，段起点 16 字节对齐，因此映射后
`lv_font_fmt_txt_glyph_dsc_t` 在 RISC-V 上不会非对齐访问。

### 4.1 头（20 B）

| 偏移 | 类型 | 字段 | 说明 |
| ---: | --- | --- | --- |
| 0 | `char[4]` | `magic` | `"UIFP"` |
| 4 | `u16` | `version` | 1 |
| 6 | `u16` | `font_count` | 5 |
| 8 | `u32` | `blob_size` | 整个镜像字节数 |
| 12 | `u32` | `payload_crc` | 从第 20 字节到 blob_size 的 CRC32（IEEE，同 `zlib.crc32`） |
| 16 | `u32` | `glyph_dsc_size` | 8（LARGE=n）或 16（LARGE=y） |

### 4.2 目录项（60 B × 5）

| 偏移 | 类型 | 字段 |
| ---: | --- | --- |
| 0 | `char[16]` | `name`（`"sc16"` 等，NUL 补齐） |
| 16 | `u32` | `offset`（相对 blob，16 对齐） |
| 20 | `u32` | `size` |
| 24 | `u32` | `glyph_count` |
| 28 | `u32` | `bitmap_size` |
| 32 | `u32` | `cmap_num` |
| 36 | `i32` | `line_height` |
| 40 | `i32` | `base_line` |
| 44 | `i32` | `underline_position` |
| 48 | `i32` | `underline_thickness` |
| 52 | `u32` | `bpp` |
| 56 | `u32` | `subpx` |

### 4.3 字体段

段头 16 B：`cmaps_off`、`glyph_dsc_off`、`bitmap_off`、保留。

- `cmaps_off` → `ui_font_cmap_pack_t[cmap_num]`（20 B/项）：
  `range_start`、`unicode_list_off`、`glyph_id_ofs_off`、`range_length`、
  `glyph_id_start`、`list_length`、`type`、pad；
- `glyph_dsc_off` → 原样的 `lv_font_fmt_txt_glyph_dsc_t[glyph_count]`
  （布局由 sdkconfig 的 `CONFIG_LV_FONT_FMT_TXT_LARGE` 决定）；
- `bitmap_off` → 原样的 `glyph_bitmap[]`（逐字形连续打包，无行对齐）；
- `unicode_list` / `glyph_id_ofs_list` 放在 cmap 表和 glyph_dsc 之后，
  2 字节对齐。

`glyph_dsc` 里的 `bitmap_index` 就是位图区内的字节偏移，**不需要重算**。
打包时会校验每个字形的跨度 `ceil(w*h*bpp/8)` 与下一个 `bitmap_index`
严格衔接 —— 解析错了会当场报错，不会等到真机花屏。

## 5. 运行期加载（`components/ui_font/ui_font.c`）

`ui_font_init()`（`ui_core_init()` 第一件事）依次做：

1. `esp_partition_find_first(DATA, ANY, "fonts")`；
2. `esp_partition_mmap(part, 0, part->size, ESP_PARTITION_MMAP_DATA, ...)`
   映射整个分区（映射区永远不释放，字体要活到关机）；
3. 校验 magic/version/`glyph_dsc_size`/blob_size/CRC；
4. 对每个字体：
   - malloc 一个 `lv_font_fmt_txt_dsc_t` 和 `cmap_num` 个
     `lv_font_fmt_txt_cmap_t`（内部 RAM，共约 3.5 KB）；
   - `dsc->glyph_bitmap` / `dsc->glyph_dsc` 指向映射区；
   - cmap 的 `unicode_list` / `glyph_id_ofs_list` 指向映射区；
   - 复制 `line_height` / `base_line` / `bpp` / `subpx` 到 `lv_font_t`，
     函数指针用 LVGL 的 `lv_font_get_glyph_dsc_fmt_txt` /
     `lv_font_get_bitmap_fmt_txt`；
5. 串 fallback 链：

   ```
   sc16(常用中文,4bpp) → jp1(常用日文,4bpp) → jp2(日文及 IME 补充,2bpp)
       → dict16(生僻字+补充表,2bpp)

   sc22(22px 标题) → sc16 链
   ```

6. 自检一次 `lv_font_get_glyph_dsc("中")`，失败只告警。

任何一步失败都会 `ESP_LOGE` 原因并退回 `lv_font_get_default()`
（中文变方框但不会崩），串口提示重烧 fonts 分区。

### 为什么 `glyph_dsc` 必须和 `LV_FONT_FMT_TXT_LARGE` 一致

`lv_font_fmt_txt_glyph_dsc_t` 有两种布局：

- `LARGE=y` 使用 16 B，`bitmap_index`/`adv_w` 32 位，box/ofs 16 位。
- 本工程使用 `LARGE=n`，每项 8 B，含 20 位 `bitmap_index`、12 位 `adv_w` 和 8 位 box/ofs。

20 位偏移按每段位图分别计算。最大的 `sc22` 位图为 963,848 B，小于 1 MiB。
打包器逐字检查字段范围，构建时还会核对整个镜像的分区容量。当前字表按
16 B 布局打包会超出分区 12,917 B。固件启动时校验镜像头里的 `glyph_dsc_size`，
和 `sizeof()` 不一致会拒绝加载。

## 6. 烧录

旧工程若保留了本地 `sdkconfig`，请确认启用上述 IME 分区来源和 MEMFS，
并关闭 `CONFIG_LV_FONT_FMT_TXT_LARGE`。升级时运行 `& .\tools\idf.ps1 -p COMx flash`
同步写入以下内容。

- bootloader / 分区表 / otadata；
- app（`mainapp`）；
- `fonts` 分区（`build/fonts.bin`，由 `esptool_py_flash_to_partition`
  注册）。

`dict` 分区仍需在首次使用时单独烧写。已有词库可继续使用。

仅在固件和镜像布局相同时单独更新字体。

```powershell
python tools\font\pack_fonts.py --verify
esptool.py --chip esp32s31 -p COMx -b 921600 write_flash 0x3B0000 build\fonts.bin
```

## 7. 常见故障

| 串口日志 | 原因 | 处理 |
| --- | --- | --- |
| `分区表里没有 fonts 分区` | 分区表是旧的 | `idf.py fullclean` + 重烧分区表 |
| `没有 UIFP 字体镜像` | fonts 分区没烧/烧的是旧数据 | `idf.py flash` |
| `CRC 校验失败` | 烧录不完整 / 镜像与分区不匹配 | 重打 `pack_fonts.py` 并重烧 |
| `glyph_dsc 布局不匹配` | blob 与 sdkconfig 的 LARGE 不一致 | 重跑 `pack_fonts.py`（自动读 sdkconfig） |
| 中文全是方框 | 加载失败退回默认字体 | 看上面的 `E ui_font` 日志 |

## 8. 体积与后续

- 加字时按 `ceil(w*h*bpp/8) + 8 B`/字估算，另计 cmap 和对齐开销。
- 22 px 字体目前 4 bpp；如果以后要腾约 470 KiB，可降到 2 bpp，
  代价是标题抗锯齿变粗（16 px 主字体不要动）。
- 未压缩明文位图是刻意选择：LVGL 的 `LV_FONT_FMT_TXT_PLAIN` 路径能把
  字形直接展开到绘制缓冲；开 `LV_USE_FONT_COMPRESSED` 会在每次渲染时解压，
  本工程不划算。
