#ifndef GTOS_PROCESS_NATIVE_LOOPBACK_ENDPOINT_H
#define GTOS_PROCESS_NATIVE_LOOPBACK_ENDPOINT_H

#include <memory/process_address_space.h>
#include <process/loopback_abi.h>

namespace gtos { namespace process {

class NativeLoopbackEndpoint {
protected:
    ~NativeLoopbackEndpoint() {}
public:
    struct Pair { uint32_t first, second; };
    // For a trusted BSP launch transaction. No TCP port is registered.
    virtual bool CreatePair(uint32_t firstOwner, uint32_t secondOwner, Pair& result) = 0;
    virtual void CloseForOwner(uint32_t owner, uint32_t handle) = 0;
    virtual int32_t Call(uint32_t owner, memory::ProcessAddressSpace& space,
        uint32_t operation, uint32_t address, uint32_t bytes) = 0;
    virtual void ReclaimOwner(uint32_t owner) = 0;
};

} }

#endif
