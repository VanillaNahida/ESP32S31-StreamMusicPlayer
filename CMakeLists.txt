# ESP32-S31-Korvo-1 流媒体音乐播放器
# 目标芯片 ESP32-S31（ESP-IDF 6.1 preview target），UI 基于 LVGL 9.5
cmake_minimum_required(VERSION 3.16)

# 显式注册输入法子目录中的 libgooglepinyin，路径可用 LVGL_PINYIN_IME_DIR 覆盖。
set(LVGL_PINYIN_IME_DIR "${CMAKE_CURRENT_LIST_DIR}/../lvgl_pinyin_ime"
    CACHE PATH "Path to the lvgl_pinyin_ime repository")

if(NOT EXISTS "${LVGL_PINYIN_IME_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
        "lvgl_pinyin_ime not found at ${LVGL_PINYIN_IME_DIR}.\n"
        "Clone https://github.com/VanillaNahida/lvgl_pinyin_ime next to this project, "
        "or pass -DLVGL_PINYIN_IME_DIR=<path>.")
endif()

set(EXTRA_COMPONENT_DIRS
    "${LVGL_PINYIN_IME_DIR}/src/third_party/libgooglepinyin"
    # 项目 components/ 的搜索只覆盖一层，故显式登记二级目录
    "${CMAKE_CURRENT_LIST_DIR}/components/services"
    "${CMAKE_CURRENT_LIST_DIR}/components/apps"
    # 解码库 espaudiocore（vendored）：自成一体的组件，放在 libs/ 下
    # 与管道的其它部分隔离。音频链路的解码全部走它，不再是 ESP-GMF。
    "${CMAKE_CURRENT_LIST_DIR}/libs/espaudiocore"
)

# 词库放在独立的 dict 分区，字体与 UI 共用 fonts 分区（见 docs/font-partition.md）。
set(LV_PINYIN_IME_EMBED_DICT OFF CACHE BOOL
    "Skip linking the 1 MB dict_pinyin.dat fallback into the application")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(esp32s31_stream_music_player)
