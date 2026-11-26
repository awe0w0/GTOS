#ifndef GTOS_PROCESS_NATIVE_FILE_ENDPOINT_H
#define GTOS_PROCESS_NATIVE_FILE_ENDPOINT_H
#include <memory/process_address_space.h>
#include <process/content_launch_abi.h>
#include <process/file_abi.h>
namespace gtos { namespace process {
// Non-owning BSP endpoint. Must outlive the activated runtime.
// Keep the core runtime independent of filesystem-private C headers/objects.
class NativeFileEndpoint {
protected:
    ~NativeFileEndpoint() {}
public:
    virtual int32_t Call(uint32_t owner,memory::ProcessAddressSpace& space,
        uint32_t operation,uint32_t request,uint32_t bytes)=0;
    // General file providers grant no access to restricted renderers.
    virtual int32_t CallContentAsset(uint32_t,memory::ProcessAddressSpace&,uint32_t,uint32_t,uint32_t) {
        return GTOS_CONTENT_LAUNCH_ERR_DENIED;
    }
    virtual int32_t MoveRegularHandle(uint32_t,uint32_t,uint32_t) {
        return GTOS_FILE_ERR_UNAVAILABLE;
    }
    virtual void CloseHandle(uint32_t,uint32_t) {}
    virtual void ReclaimOwner(uint32_t owner)=0;
};
} }
#endif
