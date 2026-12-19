# 界面与媒体

[文档首页](README.md) · [启动与任务](architecture.md) · [字体与词库](font-partition.md)

## 注册一个应用

1. 在 `components/apps/` 下创建独立组件，导出注册函数。主组件在 [main/CMakeLists.txt](../main/CMakeLists.txt) 中声明相应依赖。
2. 定义具备静态存储期的 [app_desc_t](../components/ui_core/include/ui_app_registry.h)。注册表只保存指针。为应用分配唯一 `id`，设置名称、图标、排序和页面回调。
3. 注册函数调用 `ui_app_register`。在 [app_main](../main/main.cc) 中、`ui_core_init` 之前调用注册函数。桌面按 `order` 排序，跳过 `APP_FLAG_HIDDEN`。
4. 创建页面时调用 `ui_screen_apply_default_bg`。尺寸取自 [ui_metrics.h](../components/ui_core/include/ui_metrics.h)，布局使用百分比和 flex。页面自带返回键时设置 `APP_FLAG_NO_BACK`。

## 页面生命周期

[路由](../components/ui_core/ui_router.cc)用 `ui_router_push` 和 `ui_router_pop` 管理页面。入栈后原页面可能再次显示；出栈时先恢复上一屏，再异步删除离开的屏幕。进入和退出回调管理当前页面的活动状态，对象销毁时释放绑定的资源。

[显示适配](../components/bsp/bsp_display.cc)使用 RGB565 和 `esp_lvgl_adapter` 的 PPA 加速。LVGL 9.5 原生 PPA 绘制单元是独立配置。默认刷新周期为 20 ms，实际刷新率可用 [fps](serial-commands.md) 读取。

[在线浮层](../components/apps/app_online/src/ao_overlay.cc)管理键盘与输入框的绑定。删除输入框前先解除键盘和拼音输入法的引用。[语音服务](../components/services/voice_service/voice_service.cc)以 48 kHz 采集，转换为 16 kHz 单声道后提交识别。

## 设备与图像

| 模块 | 服务或后台任务 | 页面如何使用 |
| --- | --- | --- |
| [存储](../components/services/storage_service/storage_service.cc) | 管理 SD 挂载、目录扫描和曲目索引。已挂载时每秒探测，连续两次失败后卸载 | 按当前卡状态刷新内容，跨卡不复用旧索引 |
| [图库](../components/apps/app_gallery/gallery_scan.cc) | 识别 JPG、JPEG、PNG、GIF。[解码任务](../components/apps/app_gallery/gallery_decode.cc)用请求序号过滤过期结果 | JPEG、PNG 显示 RGB565，GIF 将文件交给 LVGL 逐帧播放。箭头翻页，缩放后可拖动图片 |
| [相机](../components/services/camera_service/include/camera_service.h) | 启动后异步采集 640 × 480 图像，生成 RGB565 双缓冲预览 | [相机页](../components/apps/app_camera/app_camera.cc)读取状态、帧序号和前台缓冲索引，拍照通过请求和结果轮询完成，JPEG 保存到 `/sdcard/camera` |

[图片解码](../components/services/media_meta/mm_image.cc)对图库大图优先使用 JPEG 硬件解码或 PNG 逐行缩放。相机预览缓冲归服务所有，页面收起时先停止使用这些指针，再释放采集资源。
