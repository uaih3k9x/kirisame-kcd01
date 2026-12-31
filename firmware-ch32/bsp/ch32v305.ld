/* CH32V305CCT6。
 * Flash：0 地址别名运行，烧录地址 0x08000000（与 EVT Link.ld 相同）。
 * 容量按最保守的选择字配置取值：RAM_CODE_MOD 的各种组合中，代码区最小 128K，
 * RAM 最小 32K（CH32FV2x_V3xRM V2.5 表 32-4）。这样不论出厂配置如何都能运行。 */
ENTRY(_start)
MEMORY {
    FLASH (rx) : ORIGIN = 0x00000000, LENGTH = 128K
    RAM (rw)   : ORIGIN = 0x20000000, LENGTH = 32K
}
_stack_top = ORIGIN(RAM) + LENGTH(RAM);
_stack_min = 4K;

SECTIONS {
    .text : {
        KEEP(*(.init))
        . = ALIGN(1024);
        KEEP(*(.vectors))
        *(.text .text.*)
        *(.rodata .rodata.* .srodata .srodata.*)
        . = ALIGN(4);
    } >FLASH

    /* 启动代码不清零。前 64 字节归 bsp，之后 448 字节归体检结果块。 */
    .noinit (NOLOAD) : {
        KEEP(*(.noinit.bsp))
        . = 64;
        KEEP(*(.noinit.app))
        . = 512;
    } >RAM

    .data : ALIGN(4) {
        _data_start = .;
        *(.data .data.*)
        . = ALIGN(8);
        __global_pointer$ = . + 0x800;
        *(.sdata .sdata.*)
        . = ALIGN(4);
        _data_end = .;
    } >RAM AT>FLASH
    _data_load = LOADADDR(.data);

    .bss (NOLOAD) : ALIGN(4) {
        _bss_start = .;
        *(.sbss .sbss.* .bss .bss.* COMMON)
        . = ALIGN(4);
        _bss_end = .;
    } >RAM
    _end = .;
    ASSERT(_stack_top - _end >= _stack_min, "RAM 不足：栈少于 4 KiB")
    ASSERT(SIZEOF(.noinit) == 512, ".noinit 超出 512 字节")
}
