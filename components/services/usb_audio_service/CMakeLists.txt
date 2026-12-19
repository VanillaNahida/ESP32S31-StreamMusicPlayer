# USB Host 驱动 UAC 1.0 声卡输出。
idf_component_register(
    SRCS "usb_audio_service.cc"
    INCLUDE_DIRS "include"
    REQUIRES
        usb_host_uac
        usb
        esp_ringbuf
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-missing-field-initializers)
