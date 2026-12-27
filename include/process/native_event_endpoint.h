#ifndef GTOS_PROCESS_NATIVE_EVENT_ENDPOINT_H
#define GTOS_PROCESS_NATIVE_EVENT_ENDPOINT_H
#include <memory/process_address_space.h>
#include <process/event_abi.h>
namespace gtos { namespace process {
// Non-owning BSP endpoint, alive for the runtime lifetime. All callbacks run
// synchronously with IF clear. The callback may Select, but must not reenter
// Call/Create/Duplicate/Close/Set/Reset/ReclaimOwner or replace the notifier.
class NativeEventEndpoint {
protected:
    ~NativeEventEndpoint() {}
public:
    // A duplicated handle may belong to a different owner. Filter on the
    // underlying object, then let Select check all handles and consume signals.
    static const uint32_t AllObjects=32;
    virtual bool SetNotifier(void (*notify)(void*,uint32_t bucket),void* context)=0;
    virtual int32_t Call(uint32_t owner,memory::ProcessAddressSpace& space,
        uint32_t operation,uint32_t request,uint32_t bytes)=0;
    // Kernel snapshot only, no user pointers. PENDING means no ready event.
    // On PENDING the optional mask names every bucket to subscribe to.
    virtual int32_t Select(uint32_t owner,const uint32_t* handles,uint32_t count,
        uint32_t* pendingMask=nullptr)=0;
    virtual void ReclaimOwner(uint32_t owner)=0;
};

// The last row is for bulk owner reclamation. Every row is traversed in
// ascending slot order so automatic resets keep their original winner.
template<uint32_t Slots>
class NativeEventWaitIndex {
    static const uint32_t All=NativeEventEndpoint::AllObjects;
    uint32_t waiting[All+1][(Slots+31)/32];
public:
    NativeEventWaitIndex():waiting{} {}
    void Add(uint32_t slot,uint32_t mask) {
        const uint32_t bit=1U<<(slot%32);
        waiting[All][slot/32]|=bit;
        for (;mask;mask&=mask-1) waiting[__builtin_ctz(mask)][slot/32]|=bit;
    }
    void Remove(uint32_t slot,uint32_t mask) {
        const uint32_t keep=~(1U<<(slot%32));
        waiting[All][slot/32]&=keep;
        for (;mask;mask&=mask-1) waiting[__builtin_ctz(mask)][slot/32]&=keep;
    }
    const uint32_t* Candidates(uint32_t bucket) const {
        return waiting[bucket<All?bucket:All];
    }
};
} }
#endif
