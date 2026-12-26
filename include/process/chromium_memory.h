#ifndef __GTOS__PROCESS__CHROMIUM_MEMORY_H
#define __GTOS__PROCESS__CHROMIUM_MEMORY_H

#include <process/native_runtime.h>

namespace gtos { namespace process {
    // Child and parent use the same validated, immutable ELF. Trade unused
    // image allowance for renderer heap, never the stack or its guards.
    inline NativeElfLaunchProfile ChromiumChildProfile(NativeElfLaunchProfile root,
        NativeContentPolicy policy, uint32_t imagePages, uint32_t highFreePages) {
        const uint32_t ceiling = 128 * 1024; // 512 MiB, committed on demand
        if (policy != NativeContentPolicy::Renderer || !imagePages ||
            imagePages >= root.imagePageLimit || root.runtimePages >= ceiling ||
            highFreePages / 4 <= root.runtimePages)
            return root;
        uint32_t target = highFreePages / 4;
        if (target > ceiling) target = ceiling;
        uint32_t extra = target - root.runtimePages;
        if (extra > root.imagePageLimit - imagePages) extra = root.imagePageLimit - imagePages;
        root.imagePageLimit -= extra;
        root.runtimePages += extra;
        return root;
    }
} }
#endif
