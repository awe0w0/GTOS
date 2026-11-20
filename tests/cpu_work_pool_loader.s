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
gtos_work_user_probe_enter:
    pushl %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    movl 20(%esp),%eax
    movl %esp,(%eax)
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
    pushl $0x02
    pushl $0x23
    pushl %edx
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
    lock incl 0x40001000
2:  movl 0x40001000,%eax
    cmpl 0x40001004,%eax
    jne 2b
3:  pause
    cmpl $0,0x40001008
    je 3b
    movl %edx,%eax
    int $0x80
    ud2
WorkSmokeUserEnd:
.section .bss
.balign 16
.space 1024 * 1024
work_smoke_stack_top:
.section .note.GNU-stack,"",@progbits
