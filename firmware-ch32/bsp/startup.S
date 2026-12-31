/* 复位入口与中断向量表。
 * 依据沁恒 EVT startup_ch32v30x_D8C.S（提交 8b3699d9）重写，差别：
 *  - 全程机器态。EVT 用 mstatus=0x6088 加 mret，MPP 为 00，main 会落到用户态。
 *  - CSR 0x804（INTSYSCR）写 0：关闭硬件压栈和中断嵌套，因为普通 GCC 的
 *    interrupt 属性会自己保存寄存器，两者不能混用。
 *  - 未用的中断全部进 bsp_trap：先断显示供电，再记录现场，不原地死等。 */
    .section .init, "ax", @progbits
    .globl _start
_start:
    csrci mstatus, 8
    .option push
    .option norelax
    la gp, __global_pointer$
    .option pop
    la sp, _stack_top
    li t0, 0x1f             /* 流水线与分支预测，取值同 EVT */
    csrw 0xbc0, t0
    csrw 0x804, zero
    la t0, _vectors
    ori t0, t0, 3           /* 向量模式，表项为绝对地址，同 EVT */
    csrw mtvec, t0

    la a0, _data_load
    la a1, _data_start
    la a2, _data_end
1:  bgeu a1, a2, 2f
    lw t0, 0(a0)
    sw t0, 0(a1)
    addi a0, a0, 4
    addi a1, a1, 4
    j 1b
2:  la a1, _bss_start
    la a2, _bss_end
3:  bgeu a1, a2, 4f
    sw zero, 0(a1)
    addi a1, a1, 4
    j 3b
4:  csrsi mstatus, 8        /* 开全局中断；各中断源此时仍全部关闭 */
    call main
5:  j 5b

    /* 编号见 ch32v30x.h 的 IRQn_Type，共 104 项（0..103）。 */
    .section .vectors, "a", @progbits
    .balign 1024
    .globl _vectors
_vectors:
    .word _start
    .word bsp_trap
    .word bsp_nmi           /* 2  NMI：时钟安全系统 */
    .rept 9
    .word bsp_trap          /* 3..11，含 HardFault */
    .endr
    .word bsp_systick       /* 12 */
    .rept 4
    .word bsp_trap          /* 13..16 */
    .endr
    .word bsp_pvd           /* 17 */
    .rept 65
    .word bsp_trap          /* 18..82 */
    .endr
    .word bsp_usbfs         /* 83 */
    .rept 20
    .word bsp_trap          /* 84..103 */
    .endr
    .if (. - _vectors) != 104 * 4
    .error "向量表长度不对"
    .endif
