/* Minimal bare-metal entry for qemu-system-riscv32 -machine virt -bios none.
 * QEMU jumps to 0x80000000 in M-mode. Set up gp/sp, clear .bss, call main, report exit code. */
    .section .text.init, "ax"
    .global _start
_start:
    .option push
    .option norelax
    la      gp, __global_pointer$
    .option pop
    la      sp, __stack_top

    la      t0, __bss_start
    la      t1, __bss_end
1:  bgeu    t0, t1, 2f
    sw      zero, 0(t0)
    addi    t0, t0, 4
    j       1b
2:
    call    main
    call    qemu_exit          /* a0 = main's return value; never returns */
3:  j       3b
