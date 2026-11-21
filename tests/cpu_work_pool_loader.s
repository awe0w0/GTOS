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

.section .rodata
.global WorkSmokeUserStart,WorkSmokeUserEnd,WorkSmokeUserFault
WorkSmokeUserStart:
    movl $0x3b,%eax
    lsll %eax,%eax
    jnz 4f
    cmpl $7,%eax
    jne 4f
    movl $0x43,%eax
    lsll %eax,%eax
    jnz 4f
    cmpl $11,%eax
    jne 4f
    movl $0x4b,%eax
    lsll %eax,%eax
    jnz 4f
    cmpl $3,%eax
    jne 4f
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
    xorl %eax,%eax
    movw %ax,%fs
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
    movw %fs,%ax
    testw %ax,%ax
    jne 4f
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
WorkSmokeUserFault:
    ud2
WorkSmokeUserEnd:
.section .bss
.balign 16
.space 1024 * 1024
work_smoke_stack_top:
.section .note.GNU-stack,"",@progbits
