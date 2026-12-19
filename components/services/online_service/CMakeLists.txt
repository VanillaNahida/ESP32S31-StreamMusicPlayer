idf_component_register(
    SRCS
        "online_service.cc"
        "os_state.cc"
        "os_util.cc"
        "os_fs.cc"
        "os_http_client.cc"
        "os_json.cc"
        "os_json_mem.cc"
        "os_pl_format.cc"
        "os_playlists.cc"
        "os_search.cc"
        "os_cache.cc"
        "os_media_cache.cc"
        "os_audio_cache.cc"
        "os_stream_url.cc"
        "os_history.cc"
        "os_api.cc"
        "os_login.cc"
        "os_account.cc"
        "os_like.cc"
        "os_qq.cc"
        "os_qq_json.cc"
        "os_qq_data.cc"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_http_client
        mbedtls
        cjson
        nvs_flash
        fatfs
        esp_timer
        wifi_service
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-missing-field-initializers)

# 内置登录凭证路径相对工程根目录。嵌入凭证的固件不得公开分发。
set(ONLINE_NCM_CK_REL "${CONFIG_ONLINE_NETEASE_CK_FILE}")
if(ONLINE_NCM_CK_REL)
    set(ONLINE_NCM_CK_ABS "${CMAKE_SOURCE_DIR}/${ONLINE_NCM_CK_REL}")
    if(EXISTS "${ONLINE_NCM_CK_ABS}")
        target_add_binary_data(${COMPONENT_LIB} "${ONLINE_NCM_CK_ABS}" TEXT
                               RENAME_TO "ncm_ck_builtin")
        target_compile_definitions(${COMPONENT_LIB} PRIVATE ONLINE_NCM_CK_BUILTIN=1)
        message(STATUS "online_service: 内置网易云 cookie <- ${ONLINE_NCM_CK_REL}")
    else()
        message(STATUS
            "online_service: CONFIG_ONLINE_NETEASE_CK_FILE='${ONLINE_NCM_CK_REL}' "
            "指向的文件不存在，不嵌入内置 cookie")
    endif()
endif()
