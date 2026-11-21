#ifndef __GTOS__HARDWARECOMMUNICATION__NATIVE_ENTRY_CONTROL_H
#define __GTOS__HARDWARECOMMUNICATION__NATIVE_ENTRY_CONTROL_H
#include <common/types.h>

namespace gtos { namespace hardwarecommunication {
    // Qualify the CPU before installing or using a user return path. The
    // interrupt gate is the only native entry point on this processor.
    inline bool DisableNativeFastEntry() {
        uint32_t a, b, c, d;
        asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0));
        const bool intel = b == 0x756E6547U && d == 0x49656E69U && c == 0x6C65746EU;
        if (a < 1) return false;
        asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
        if (!(d & (1U << 5))) return false;
        if (d & (1U << 11)) {
            // Early Pentium Pro/II advertised SEP without usable fast entry.
            const uint32_t family = (a >> 8) & 15;
            const uint32_t model = ((a >> 4) & 15) | ((a >> 12) & 0xF0);
            if (intel && family == 6 && (model < 3 || (model == 3 && (a & 15) < 3)))
                return false;
            for (uint32_t msr = 0x174; msr <= 0x176; ++msr) {
                asm volatile("wrmsr" : : "c"(msr), "a"(0), "d"(0) : "memory");
                asm volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(msr));
                if (a || d) return false;
            }
        }
        asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000U), "c"(0));
        if (a >= 0x80000001U) {
            asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000001U), "c"(0));
            if (d & (1U << 11)) {
                asm volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(0xC0000080U));
                a &= ~1U;
                asm volatile("wrmsr" : : "c"(0xC0000080U), "a"(a), "d"(d) : "memory");
                asm volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(0xC0000080U));
                if (a & 1U) return false;
            }
        }
        return true;
    }
} }
#endif
