#ifndef GTOS_PROCESS_SCHEDULING_ABI_H
#define GTOS_PROCESS_SCHEDULING_ABI_H

#include <process/abi.h>

// int 0x80 with EBX=ECX=0. On success EAX is the count of logical CPUs
// available to the calling process, including the bootstrap processor.
// The count describes scheduling capacity shared with other processes.
#define GTOS_SYS_PROCESS_AVAILABLE_CPUS 0x4719U
#define GTOS_PROCESS_AVAILABLE_CPUS_LIMIT 8U

#if defined(__cplusplus) && defined(__GTOS__) && defined(__i386__)
namespace gtos {
namespace native {
inline unsigned AvailableProcessors() {
    unsigned result = GTOS_SYS_PROCESS_AVAILABLE_CPUS;
    asm volatile("int $0x80" : "+a"(result) : "b"(0U), "c"(0U) : "cc");
    if (result == static_cast<unsigned>(GTOS_ERR_UNSUPPORTED)) return 1;
    if (!result || result > GTOS_PROCESS_AVAILABLE_CPUS_LIMIT) __builtin_trap();
    return result;
}
}
}
#endif

#endif
