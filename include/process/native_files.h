#ifndef GTOS_PROCESS_NATIVE_FILES_H
#define GTOS_PROCESS_NATIVE_FILES_H
#include <process/native_file_endpoint.h>
#include <process/file_abi.h>
namespace gtos { namespace storage { class FileStore; } }
namespace gtos { namespace process {
struct NativeFileStatistics {
    uint32_t calls,reclaims,released,reclaimFailures;
    int32_t lastReclaimError;
    uint32_t profileQueries,profileTotalKiB,profileFreeKiB;
};
class NativeFiles:public NativeFileEndpoint {
    storage::FileStore& store;
    storage::FileStore* const profile;
    const char* const writeDirectory;
    uint8_t (*const bulkReadBuffer)[GTOS_FILE_BULK_READ_LIMIT];
    uint8_t bounce[GTOS_FILE_TRANSFER_LIMIT];
    char paths[2][GTOS_FILE_PATH_LIMIT];
    NativeFileStatistics statistics;
    template<class Request>
    int32_t Snapshot(memory::ProcessAddressSpace& space,uint32_t address,uint32_t bytes,Request& request);
    int32_t ReadPathWithCheckedLayout(memory::ProcessAddressSpace& space,uint32_t address,
        uint32_t bytes,uint32_t index=0);
    bool CanModifyPath(const char* path) const;
    storage::FileStore& PathStore(const char* path) const;
    storage::FileStore& HandleStore(uint32_t handle) const;
    int32_t Dispatch(uint32_t owner,memory::ProcessAddressSpace& space,uint32_t operation,
        uint32_t request,uint32_t bytes,bool contentAssetsOnly);
    NativeFiles(const NativeFiles&);
    NativeFiles& operator=(const NativeFiles&);
public:
    // The optional absolute directory must outlive this endpoint. It permits
    // changes to its descendants while protecting the mount's other paths.
    // The optional bulk buffer is private to this endpoint and outlives it.
    // A split endpoint uses odd asset handles and even profile handles.
    // The profile store is private to this endpoint and mounts writeDirectory.
    explicit NativeFiles(storage::FileStore& files,const char* writeDirectory=0,
        uint8_t (*bulkReadBuffer)[GTOS_FILE_BULK_READ_LIMIT]=0,storage::FileStore* profileStore=0);
    virtual int32_t Call(uint32_t owner,memory::ProcessAddressSpace& space,
        uint32_t operation,uint32_t request,uint32_t bytes);
    int32_t CallContentAsset(uint32_t owner,memory::ProcessAddressSpace& space,
        uint32_t operation,uint32_t request,uint32_t bytes) override;
    int32_t MoveRegularHandle(uint32_t owner,uint32_t handle,uint32_t to) override;
    void CloseHandle(uint32_t owner,uint32_t handle) override;
    virtual void ReclaimOwner(uint32_t owner);
    NativeFileStatistics Statistics() const;
};
} }
#endif
