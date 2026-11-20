.section .multiboot
.long 0x1BADB002
.long 3
.long -(0x1BADB002 + 3)
.section .text
.global loader
.extern WorkPoolSmoke
loader:
    cli
    cld
    movl $work_smoke_stack_top,%esp
    andl $-16,%esp
    subl $8,%esp
    pushl %eax
    pushl %ebx
    call WorkPoolSmoke
1:  cli
    hlt
    jmp 1b
.global WorkSmokeTimerEntry
.extern workSmokeTicks
WorkSmokeTimerEntry:
    pushal
    cld
    incl workSmokeTicks
    movb $0x20,%al
    outb %al,$0x20
    popal
    iret
.global WorkSmokeUnexpectedEntry
.extern WorkSmokeUnexpected
WorkSmokeUnexpectedEntry:
    cli
    cld
    andl $-16,%esp
    call WorkSmokeUnexpected
    jmp 1b

# The diagnostic AP enters a sealed native address space, then a CPL3 trap
# restores its parked ring-0 continuation on a separate supervisor stack.
.global gtos_work_user_probe_enter
.extern native_fp_restore_asm
gtos_work_user_probe_enter:
    pushl %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    movl 20(%esp),%eax
    movl %esp,(%eax)
    movl 36(%esp),%eax
    testl %eax,%eax
    jz .Lprobe_enter_integer
    pushl %eax
    call native_fp_restore_asm
    addl $4,%esp
.Lprobe_enter_integer:
    movl 24(%esp),%eax
    movl %eax,%cr3
    movl 28(%esp),%edx
    movl 32(%esp),%ecx
    movw $0x2b,%ax
    movw %ax,%ds
    movw %ax,%es
    movw %ax,%fs
    movw %ax,%gs
    pushl $0x2b
    pushl %ecx
    pushl $0x202
    pushl $0x23
    pushl %edx
    iret

# Restore the saved pushal/iret frame instead of restarting the entry point.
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
    jz .Lprobe_resume_integer
    pushl %eax
    call native_fp_restore_asm
    addl $4,%esp
.Lprobe_resume_integer:
    movl 24(%esp),%eax
    movl %eax,%cr3
    movl 28(%esp),%esi
    subl $52,%esp
    movl %esp,%edi
    movl $13,%ecx
    cld
    rep movsl
    movw $0x2b,%ax
    movw %ax,%ds
    movw %ax,%es
    movw %ax,%fs
    movw %ax,%gs
    popal
    iret

.global gtos_work_user_probe_interrupt
.extern gtos_work_user_probe_return
gtos_work_user_probe_interrupt:
    pushal
    cld
    movw $0x18,%ax
    movw %ax,%ds
    movw %ax,%es
    movw %ax,%fs
    movw %ax,%gs
    movl %esp,%eax
    andl $-16,%esp
    subl $12,%esp
    pushl %eax
    call gtos_work_user_probe_return
    jmp .Lprobe_leave_user

.global gtos_work_user_probe_preempt_interrupt
.extern gtos_work_user_probe_preempt
gtos_work_user_probe_preempt_interrupt:
    pushal
    cld
    movw $0x18,%ax
    movw %ax,%ds
    movw %ax,%es
    movw %ax,%fs
    movw %ax,%gs
    movl %esp,%ebp
    andl $-16,%esp
    subl $12,%esp
    pushl %ebp
    call gtos_work_user_probe_preempt
    testl %eax,%eax
    jnz .Lprobe_leave_user
    movl %ebp,%esp
    popal
    iret

.Lprobe_leave_user:
    movl %eax,%esp
    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    ret

.section .rodata
.global WorkSmokeUserStart,WorkSmokeUserEnd
WorkSmokeUserStart:
    pushl $0x43504c33
    popl %edx
    cmpl $0,0x4000100c
    je .Lprobe_skip_fp_init
    subl $4,%esp
    stmxcsr (%esp)
    popl %eax
    cmpl $0x1f80,%eax
    jne 4f
    movd %esp,%xmm7
    pushl %esp
    fildl (%esp)
    addl $4,%esp
.Lprobe_skip_fp_init:
    movl $0x11111111,%ebx
    movl $0x22222222,%ecx
    movl $0x33333333,%ebp
    movl $0x44444444,%esi
    movl $0x55555555,%edi
    lock incl 0x40001000
2:  movl 0x40001000,%eax
    cmpl 0x40001004,%eax
    jne 2b
3:  pause
    cmpl $0,0x40001008
    je 3b
    cmpl $0,0x4000100c
    je .Lprobe_skip_fp_check
    movd %xmm7,%eax
    cmpl %esp,%eax
    jne 4f
    subl $4,%esp
    fistpl (%esp)
    popl %eax
    cmpl %esp,%eax
    jne 4f
.Lprobe_skip_fp_check:
    movl %edx,%eax
    cmpl $0x11111111,%ebx
    jne 4f
    cmpl $0x22222222,%ecx
    jne 4f
    cmpl $0x33333333,%ebp
    jne 4f
    cmpl $0x44444444,%esi
    jne 4f
    cmpl $0x55555555,%edi
    jne 4f
    jmp 5f
4:  xorl %eax,%eax
5:
    int $0x80
    ud2
WorkSmokeUserEnd:
.section .bss
.balign 16
.space 1024 * 1024
work_smoke_stack_top:
.section .note.GNU-stack,"",@progbits
