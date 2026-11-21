.section .text
.code32
.extern gtos_work_ap_trap, native_fp_restore_asm
.macro SaveApFrame
    pushl %ebp
    pushl %edi
    pushl %esi
    pushl %edx
    pushl %ecx
    pushl %ebx
    pushl %eax
    xorl %eax,%eax
    movw %ds,%ax
    pushl %eax
    movw %es,%ax
    pushl %eax
    movw %fs,%ax
    pushl %eax
    movw %gs,%ax
    pushl %eax
    # SS is the supervisor data selector in both the startup and local GDTs.
    movw %ss,%ax
    movw %ax,%ds
    movw %ax,%es
    movw %ax,%fs
    movw %ax,%gs
    cld
.endm

.macro ReturnApFrame
    popl %gs
    popl %fs
    popl %es
    popl %ds
    popl %eax
    popl %ebx
    popl %ecx
    popl %edx
    popl %esi
    popl %edi
    popl %ebp
    addl $8,%esp
    iret
.endm

.macro AP_EXCEPTION num
.Lap_exception_\num:
    .if (\num != 8) && (\num != 10) && (\num != 11) && (\num != 12) && (\num != 13) && (\num != 14) && (\num != 17) && (\num != 21) && (\num != 29) && (\num != 30)
        pushl $0
    .endif
    pushl $\num
    jmp .Lap_common
.endm
.irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    AP_EXCEPTION \n
.endr
.global gtos_work_wake_interrupt, gtos_work_spurious_interrupt, gtos_work_unexpected_interrupt
.global gtos_work_user_probe_interrupt, gtos_work_user_probe_preempt_interrupt
gtos_work_wake_interrupt:
    pushl $0
    pushl $0xF0
    jmp .Lap_common
gtos_work_spurious_interrupt:
    pushl $0
    pushl $0xFF
    jmp .Lap_common
gtos_work_user_probe_interrupt:
    pushl $0
    pushl $0x80
    jmp .Lap_common
gtos_work_user_probe_preempt_interrupt:
    pushl $0
    pushl $0xF1
    jmp .Lap_common
gtos_work_unexpected_interrupt:
    pushl $0
    pushl $0xFE
.Lap_common:
    SaveApFrame
    movl %esp,%ebp
    andl $-16,%esp
    subl $12,%esp
    pushl %ebp
    call gtos_work_ap_trap
    testl %eax,%eax
    jz .Lap_return
    # A stopped user context returns to the parked supervisor continuation.
    movl %eax,%esp
    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    ret
.Lap_return:
    movl %ebp,%esp
    ReturnApFrame

.global gtos_work_user_probe_resume
gtos_work_user_probe_resume:
    pushl %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    movl 20(%esp),%eax
    movl %esp,(%eax)
    movl 32(%esp),%eax
    testl %eax,%eax
    jz .Lap_resume_integer
    pushl %eax
    call native_fp_restore_asm
    addl $4,%esp
.Lap_resume_integer:
    movl 24(%esp),%eax
    movl %eax,%cr3
    movl 28(%esp),%esi
    # The full CPL3 CPUState is eighteen words including the saved ESP/SS.
    subl $72,%esp
    movl %esp,%edi
    movl $18,%ecx
    cld
    rep movsl
    ReturnApFrame
.section .rodata
.balign 4
.global gtos_work_exception_table
gtos_work_exception_table:
.irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    .long .Lap_exception_\n
.endr
.section .note.GNU-stack,"",@progbits
