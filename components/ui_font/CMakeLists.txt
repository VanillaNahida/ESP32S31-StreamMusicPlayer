# 只编译加载器。字形源文件用于生成 fonts 分区镜像，禁止加入 SRCS。
idf_component_register(
    SRCS
        "ui_font.c"
    INCLUDE_DIRS "include"
    REQUIRES
        lvgl
        esp_partition
        heap
        esp_rom
)

# 字形变化时重新打包 fonts.bin，随分区表一同烧录。
set(UI_FONT_C_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/ui_font_sc16.c"
    "${CMAKE_CURRENT_LIST_DIR}/ui_font_sc22.c"
    "${CMAKE_CURRENT_LIST_DIR}/ui_font_jp1_16.c"
    "${CMAKE_CURRENT_LIST_DIR}/ui_font_jp2_16.c"
    "${CMAKE_CURRENT_LIST_DIR}/ui_font_dict16.c"
)
set(UI_FONT_PACK_SCRIPT "${CMAKE_SOURCE_DIR}/tools/font/pack_fonts.py")
set(UI_FONT_BIN "${CMAKE_BINARY_DIR}/fonts.bin")

# 按本次构建的 sdkconfig 选择描述符布局，兼容 -DSDKCONFIG 指定的配置文件。
idf_build_get_property(python PYTHON)
idf_build_get_property(sdkconfig SDKCONFIG)
if(CONFIG_LV_FONT_FMT_TXT_LARGE)
    set(font_layout --large)
else()
    set(font_layout --small)
endif()
add_custom_command(
    OUTPUT "${UI_FONT_BIN}"
    COMMAND "${python}" "${UI_FONT_PACK_SCRIPT}" --out "${UI_FONT_BIN}" ${font_layout} --verify
    DEPENDS ${UI_FONT_C_SOURCES} "${UI_FONT_PACK_SCRIPT}" "${sdkconfig}"
    COMMENT "打包 UI 位图字体 -> fonts.bin（fonts 分区）"
    VERBATIM
)
add_custom_target(ui_font_bin ALL DEPENDS "${UI_FONT_BIN}")
# 扩充字表或沿用旧版 LARGE 配置时，在构建阶段就检查 fonts 分区是否装得下。
partition_table_add_check_size_target(ui_font_check_size
    DEPENDS ui_font_bin
    BINARY_PATH "${UI_FONT_BIN}"
    PARTITION_TYPE data PARTITION_SUBTYPE 0x41
)
add_dependencies(${COMPONENT_LIB} ui_font_check_size)

if(TARGET flash)
    esptool_py_flash_to_partition(flash "fonts" "${UI_FONT_BIN}")
    add_dependencies(flash ui_font_check_size)
else()
    message(WARNING
        "ui_font: 没有 flash 目标，fonts.bin 不会自动烧写；"
        "请手动执行 idf.py flash 或 esptool.py write_flash <fonts 分区偏移> ${UI_FONT_BIN}")
endif()
