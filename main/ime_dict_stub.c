/* 为内嵌词库符号提供空定义，实际词库从 dict 分区加载。 */
#include <stdint.h>

/* 占位 1 字节；真正的长度由 start/end 指向同一地址表达（= 0） */
const uint8_t _binary_dict_pinyin_dat_start[1]
    __attribute__((section(".rodata.ime_dict_stub"), used)) = { 0 };

extern const uint8_t _binary_dict_pinyin_dat_end[1]
    __attribute__((alias("_binary_dict_pinyin_dat_start")));
