# Microsoft x64 ABI: RCX = ELF entry, RDX = tags, R8 = low stack top.
# The loader copies this entire position-independent block below 4 GiB.
.text
.globl bridge, bridge_end
bridge:
    cli
    cld
    movl %ecx, %edi
    movl %edx, %ebx
    movq %r8, %rsp
    leaq gdt(%rip), %rax
    pushq %rax
    pushw $31
    lgdt (%rsp)
    addq $10, %rsp
    movq %cr4, %rax
    andq $~(1 << 17), %rax  # PCIDE must be off before clearing PG.
    movq %rax, %cr4
    pushq $0x10
    leaq compat(%rip), %rax
    pushq %rax
    lretq
.code32
compat:
    movw $0x18, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl %cr0, %eax
    andl $0x7fffffff, %eax
    movl %eax, %cr0
    movl $0xc0000080, %ecx
    rdmsr
    andl $~(1 << 8), %eax
    wrmsr
    xorl %eax, %eax
    movl %eax, %cr4
    movl $0x36d76289, %eax
    jmp *%edi
.balign 8
gdt:
    .quad 0, 0, 0x00cf9b000000ffff, 0x00cf93000000ffff
bridge_end:
.code64
