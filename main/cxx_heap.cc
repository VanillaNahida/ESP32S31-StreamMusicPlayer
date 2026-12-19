/* 全局 C++ 分配失败时返回空指针。调用方须检查结果，链接时保留 cxx_heap_anchor。 */
#include <cstddef>
#include <new>

#include "esp_heap_caps.h"
#include "esp_log.h"

namespace {

const char *TAG = "cxx_heap";

/* libgooglepinyin 用 new 出来的内存装 double，必须 8 字节对齐 */
constexpr size_t kAlign = 8;

void *cxx_alloc(size_t size)
{
    if (size == 0) {
        size = 1;   /* C++ 要求 new(0) 返回唯一的非空指针 */
    }

    /* 与 lvgl_pinyin_ime 的分配策略一致：先 PSRAM，再内部 RAM */
    void *p = heap_caps_aligned_alloc(kAlign, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p == nullptr) {
        p = heap_caps_aligned_alloc(kAlign, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (p == nullptr) {
        /* 这条日志是重启现场唯一的线索：能看出是谁、要多少、还剩多少 */
        ESP_LOGE(TAG, "out of memory: new %u bytes failed (PSRAM free %u, internal free %u)",
                 (unsigned)size,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    }
    return p;
}

void cxx_free(void *ptr)
{
    if (ptr != nullptr) {
        heap_caps_free(ptr);
    }
}

}   // namespace

void *operator new(std::size_t size)
{
    return cxx_alloc(size);
}

void *operator new[](std::size_t size)
{
    return cxx_alloc(size);
}

void operator delete(void *ptr) noexcept
{
    cxx_free(ptr);
}

void operator delete[](void *ptr) noexcept
{
    cxx_free(ptr);
}

/* sized delete：C++14 起编译器可能优先调用这一对 */
void operator delete(void *ptr, std::size_t) noexcept
{
    cxx_free(ptr);
}

void operator delete[](void *ptr, std::size_t) noexcept
{
    cxx_free(ptr);
}

/*
 * 链接锚点（必须有，否则上面这些定义进不了镜像）
 * ---------------------------------------------------------------------------
 * 静态库只按"当前还没解析的符号"收成员，而 libgooglepinyin 排在 libmain.a
 * 之后：等轮到它引用 operator new 时，libmain.a 早就处理完了，
 * cxx_heap.cc.obj 永远不会被拉出来 —— 结果 operator new 还是 libstdc++ 那个
 * 抛 std::bad_alloc 的版本，崩溃照旧（这就是 ime_dict_stub.c / main.cc 里
 * 记录过的同一个坑）。
 *
 * 所以 main.cc 里主动引用一次这个符号，把本成员从 libmain.a 里拉出来。
 */
extern "C" void cxx_heap_anchor(void)
{
}