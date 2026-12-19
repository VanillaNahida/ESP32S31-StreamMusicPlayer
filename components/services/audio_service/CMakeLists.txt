# espaudiocore 解码到 PCM 环形缓冲，输出层统一转换为 48 kHz 双声道 16 bit。
idf_component_register(
    SRCS
        "audio_service.cc"
        "audio_engine.cc"
        "audio_output.cc"
        "audio_http.cc"
        "audio_seek.cc"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    REQUIRES
        bsp
        esp_codec_dev
        media_meta
        bt_service
        play_state
        # USB 声卡（UAC 1.0）输出：插拔检测 + 推流，拔出时切回板载也在这里
        usb_audio_service
        # 解码库（根 CMakeLists 里以 EXTRA_COMPONENT_DIRS 注册 libs/espaudiocore）
        espaudiocore
        # 重采样：espaudiocore 不做采样率/声道转换，由输出级补上
        esp_asrc
        # 在线传输（自研，替代 GMF 的 esp_gmf_io_http）
        esp_http_client
        mbedtls            # esp_crt_bundle：https 流也要校验证书
        esp_ringbuf
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-missing-field-initializers)
