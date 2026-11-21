#ifndef GTOS_PROCESS_IDENTITY_ABI_H
#define GTOS_PROCESS_IDENTITY_ABI_H

// i386 int 0x80, EAX=operation. No input addresses or target IDs.
// On success EAX=0, EBX=own process ID, EDX=current thread ID.
// Other GPRs and segments are preserved. Older kernels return -ENOSYS.
#define GTOS_SYS_PROCESS_IDENTITY 0x4718U

// Optional i386 LSL queries. The scheduler publishes these non-present data
// descriptors for the running user task. Zero or an unavailable selector
// requires the syscall. The slot limit encodes the index plus one.
#define GTOS_IDENTITY_PROCESS_SELECTOR 0x3BU
#define GTOS_IDENTITY_THREAD_SELECTOR 0x43U
#define GTOS_IDENTITY_SLOT_SELECTOR 0x4BU
#define GTOS_IDENTITY_LIMIT 0xFFFFFU

#if defined(__cplusplus) && defined(__GTOS__) && defined(__i386__)
#include <process/info_abi.h>

namespace gtos {
namespace native {
struct ProcessIdentity {
    unsigned process_id;
    unsigned thread_id;
};

namespace detail {
inline unsigned ReadIdentityLimit(unsigned short selector) {
    unsigned value = 0;
    // LSL leaves its destination unchanged if the selector is unavailable.
    asm volatile("lsll %w1, %0" : "+r"(value) : "r"(selector) : "cc");
    return value <= GTOS_IDENTITY_LIMIT ? value : 0;
}

inline ProcessIdentity ReadProcessIdentitySyscall() {
    ProcessIdentity identity;
    unsigned call = GTOS_SYS_PROCESS_IDENTITY;
    asm volatile("int $0x80"
                 : "+a"(call), "=b"(identity.process_id), "=d"(identity.thread_id)
                 : : "cc");
    if (call == static_cast<unsigned>(GTOS_PROCESS_INFO_ERR_UNSUPPORTED)) {
        GtosProcessInfoResult result = {};
        GtosProcessInfoRequest request = {GTOS_PROCESS_INFO_ABI_VERSION, 0,
            reinterpret_cast<unsigned>(&result), sizeof(result)};
        call = GTOS_SYS_PROCESS_INFO;
        asm volatile("int $0x80" : "+a"(call)
                     : "b"(reinterpret_cast<unsigned>(&request)), "c"(sizeof(request))
                     : "memory", "cc");
        if (result.version != GTOS_PROCESS_INFO_ABI_VERSION) __builtin_trap();
        identity = {result.process_id, result.thread_id};
    }
    if (call || !identity.process_id || !identity.thread_id
        || identity.process_id > 0x7fffffffU || identity.thread_id > 0x7fffffffU)
        __builtin_trap();
    return identity;
}
}

inline ProcessIdentity CurrentProcessIdentity() {
    const unsigned thread = detail::ReadIdentityLimit(GTOS_IDENTITY_THREAD_SELECTOR);
    const unsigned process = detail::ReadIdentityLimit(GTOS_IDENTITY_PROCESS_SELECTOR);
    return thread && process ? ProcessIdentity{process, thread} : detail::ReadProcessIdentitySyscall();
}

inline unsigned CurrentThreadIdentity() {
    const unsigned thread = detail::ReadIdentityLimit(GTOS_IDENTITY_THREAD_SELECTOR);
    return thread ? thread : detail::ReadProcessIdentitySyscall().thread_id;
}
}
}
#endif

#endif
