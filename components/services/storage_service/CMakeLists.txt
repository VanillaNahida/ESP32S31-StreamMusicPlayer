idf_component_register(
    SRCS
        "storage_service.cc"
        "sd_bench.cc"       # SD 顺序读写测速（设置 → 存储 →「顺序读写测速」）
    INCLUDE_DIRS "include"
    REQUIRES
        bsp
        fatfs
        media_meta    # 扫描时读内嵌 ID3/Vorbis 标签（标题/歌手优先用标签）
        esp_timer     # 测速计时：esp_timer_get_time()
        heap          # 测速缓冲：heap_caps_malloc(MALLOC_CAP_SPIRAM)
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-missing-field-initializers)
