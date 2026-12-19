idf_component_register(
    SRCS
        "ui_metrics.cc"
        "ui_spring.cc"
        "ui_app_registry.cc"
        "ui_router.cc"
        "ui_core.cc"
        "ui_ba.cc"          # 碧蓝档案风格弹窗工具箱（见 include/ui_ba.h）
        "ui_status_bar.cc"
        "ui_home.cc"
        "ui_home_bg.cc"
        "ui_control_center.cc"
        "ui_volume_panel.cc"
        "ui_gesture.cc"
        "ui_icons.c"
    INCLUDE_DIRS "include"
    REQUIRES
        lvgl
        ui_font
        esp_lvgl_adapter
        esp_board_manager
        esp_timer
        bsp
        audio_service
        media_meta
        storage_service
        wifi_service       # 状态栏的 Wi-Fi 图标（只看状态，不直接碰 esp_wifi）
        bt_service         # 状态栏的蓝牙图标
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-missing-field-initializers)

# 嵌入首页背景 JPEG，运行时解码。
set(HOME_BG_JPG "${CMAKE_SOURCE_DIR}/assets/background.jpg")
if(EXISTS "${HOME_BG_JPG}")
    target_add_binary_data(${COMPONENT_LIB} "${HOME_BG_JPG}" BINARY
                           RENAME_TO "home_bg_jpg")
    message(STATUS "ui_core: 首页背景图 <- assets/background.jpg")
else()
    message(WARNING "ui_core: 找不到 assets/background.jpg（见 ui_home_bg.cc）")
endif()
