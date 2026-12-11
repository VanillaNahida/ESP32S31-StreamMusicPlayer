idf_component_register(
    SRCS "camera_service.cc"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_board_manager   # dev_camera.h / esp_video（DVP 采集）
        esp_video           # linux/videodev2.h、VIDIOC_*_SENSOR_FMT
        esp_new_jpeg        # 640x480 YUV422 -> JPG 软件编码
)
