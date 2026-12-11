idf_component_register(
    SRCS "app_camera.cc"
    INCLUDE_DIRS "include"
    REQUIRES
        lvgl
        ui_core
        camera_service
        storage_service
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-missing-field-initializers)
