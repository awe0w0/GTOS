#ifndef GTOS_PROCESS_CLOCK_PAGE_ABI_H
#define GTOS_PROCESS_CLOCK_PAGE_ABI_H

// Read-only snapshot of the same delivered-PIT clock as GTOS_SYS_CLOCK_READ.
// EAX=GTOS_SYS_CLOCK_MAP, EBX=version, ECX=0. EAX receives status and, on
// success, EBX receives the process's page address. Repeated calls return
// the same mapping until the process is reaped. The app cannot unmap it.
#define GTOS_SYS_CLOCK_MAP 0x476eU
#define GTOS_CLOCK_PAGE_ABI_VERSION 1U
#define GTOS_CLOCK_PAGE_BYTES 4096U

typedef struct GtosClockPage {
    unsigned version, sequence;
    int status;
    unsigned resolution_us;
    unsigned microseconds_low, microseconds_high, ticks_low, ticks_high;
} GtosClockPage;

#if defined(__cplusplus)
static_assert(sizeof(GtosClockPage) == 32, "Clock page ABI");
#endif

#endif
