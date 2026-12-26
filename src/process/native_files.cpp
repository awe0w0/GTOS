#include <process/native_files.h>
#include <process/abi.h>
#include <process/profile_space_abi.h>
#include <storage/filestore.h>
#include <storage/content_volume_layout.h>
#include <memory/criticalsection.h>
using namespace gtos::process;
using gtos::memory::ProcessAddressSpace;
using gtos::memory::InterruptGuard;
using gtos::storage::FileStore;
static_assert(GTOS_PROFILE_SPACE_VERSION==GTOS_FILE_ABI_VERSION&&GTOS_PROFILE_PATH_LIMIT==GTOS_FILE_PATH_LIMIT,
    "Profile queries use the file request snapshot and path checks");
static_assert(FileStore::Read==GTOS_FILE_READ&&FileStore::Write==GTOS_FILE_WRITE
    &&FileStore::ReadWrite==GTOS_FILE_READ_WRITE&&FileStore::Create==GTOS_FILE_CREATE
    &&FileStore::Exclusive==GTOS_FILE_EXCLUSIVE&&FileStore::Truncate==GTOS_FILE_TRUNCATE
    &&FileStore::Append==GTOS_FILE_APPEND&&FileStore::Temporary==GTOS_FILE_TEMPORARY,"Real store open flags");
static_assert(LFS_TYPE_REG==GTOS_FILE_TYPE_REGULAR&&LFS_TYPE_DIR==GTOS_FILE_TYPE_DIRECTORY,"Real file types");
namespace {
    int64_t Offset(uint32_t low,uint32_t high) {
        return (int64_t)(int32_t)high*4294967296LL+low;
    }
    GtosFileInfo Info(const FileStore::Info& value) {
        GtosFileInfo result={};result.version=GTOS_FILE_ABI_VERSION;result.type=value.type;result.bytes=value.size;
        for (uint32_t i=0;i<sizeof(result.name);i++) result.name[i]=value.name[i];
        return result;
    }
    bool SamePath(const char* first,const char* second) {
        while (*first&&*first==*second) { ++first; ++second; }
        return *first==*second;
    }
    bool ContentAsset(const char* path,bool stat) {
        constexpr const char* assets[]={
            GTOS_CONTENT_ASSET_DIRECTORY "/icudtl.dat",
            GTOS_CONTENT_ASSET_DIRECTORY "/snapshot_blob.bin",
            GTOS_CONTENT_ASSET_DIRECTORY "/resources.pak",
            GTOS_CONTENT_ASSET_DIRECTORY "/chrome_100_percent.pak",
            GTOS_CONTENT_ASSET_DIRECTORY "/chrome_200_percent.pak",
            GTOS_CONTENT_ASSET_DIRECTORY "/locales/en-US.pak",
            GTOS_CONTENT_ASSET_DIRECTORY "/Roboto-Regular.ttf",
            GTOS_CONTENT_ASSET_DIRECTORY "/GTOSHanWeb.otf",
        };
        for (const char* asset:assets) if (SamePath(path,asset)) return true;
        return stat&&(SamePath(path,GTOS_CONTENT_ASSET_DIRECTORY)
            ||SamePath(path,GTOS_CONTENT_ASSET_DIRECTORY "/locales"));
    }
}
NativeFiles::NativeFiles(FileStore& files,const char* directory,
                       uint8_t (*bulkBuffer)[GTOS_FILE_BULK_READ_LIMIT],FileStore* profileStore)
    :store(files),profile(directory?profileStore:0),writeDirectory(directory),
     bulkReadBuffer(bulkBuffer),statistics() {}

FileStore& NativeFiles::PathStore(const char* path) const {
    return profile&&(SamePath(path,writeDirectory)||CanModifyPath(path))?*profile:store;
}
FileStore& NativeFiles::HandleStore(uint32_t handle) const {
    return profile&&!(handle&1U)?*profile:store;
}

bool NativeFiles::CanModifyPath(const char* path) const {
    if (!writeDirectory) return true;
    for (const char* prefix=writeDirectory;*prefix;++prefix,++path)
        if (*path!=*prefix) return false;
    if (*path!='/'||!path[1]) return false;
    // LittleFS resolves dot components and repeated separators. Only accept
    // canonical descendants so neither rename operand can leave the directory.
    for (++path;;) {
        const char* end=path;
        while (*end&&*end!='/') ++end;
        if (end==path||(path[0]=='.'&&(end-path==1||(end-path==2&&path[1]=='.'))))
            return false;
        if (!*end) return true;
        path=end+1;
    }
}
template<class Request>
int32_t NativeFiles::Snapshot(ProcessAddressSpace& space,uint32_t address,uint32_t bytes,Request& request) {
    if (bytes!=sizeof(request)) return GTOS_FILE_ERR_INVALID;
    if (!space.CheckCopyLayout()||!space.CopyFromUserWithCheckedLayout(&request,address,sizeof(request)))
        return GTOS_FILE_ERR_BAD_ADDRESS;
    return request.version==GTOS_FILE_ABI_VERSION?0:GTOS_FILE_ERR_VERSION;
}
int32_t NativeFiles::ReadPathWithCheckedLayout(ProcessAddressSpace& space,uint32_t address,
        uint32_t bytes,uint32_t index) {
    if (bytes<2) return GTOS_FILE_ERR_INVALID;
    if (bytes>GTOS_FILE_PATH_LIMIT) return GTOS_FILE_ERR_TOO_LARGE;
    if (!space.CopyFromUserWithCheckedLayout(paths[index],address,bytes)) return GTOS_FILE_ERR_BAD_ADDRESS;
    if (paths[index][bytes-1]) return GTOS_FILE_ERR_INVALID;
    for (uint32_t i=0;i<bytes-1;i++) if (!paths[index][i]) return GTOS_FILE_ERR_INVALID;
    return 0;
}
int32_t NativeFiles::Call(uint32_t owner,ProcessAddressSpace& space,uint32_t operation,uint32_t address,uint32_t bytes) {
    return Dispatch(owner,space,operation,address,bytes,false);
}
int32_t NativeFiles::CallContentAsset(uint32_t owner,ProcessAddressSpace& space,
        uint32_t operation,uint32_t address,uint32_t bytes) {
    switch (operation) {
    case GTOS_SYS_FILE_OPEN: case GTOS_SYS_FILE_STAT: case GTOS_SYS_FILE_READ:
    case GTOS_SYS_FILE_READ_AT: case GTOS_SYS_FILE_READ_BULK_AT: case GTOS_SYS_FILE_SEEK:
    case GTOS_SYS_FILE_SIZE: case GTOS_SYS_FILE_HANDLE_INFO: case GTOS_SYS_FILE_CLOSE:
    case GTOS_SYS_FILE_STREAM_MODE: case GTOS_SYS_FILE_DUP:
        return Dispatch(owner,space,operation,address,bytes,true);
    default:return GTOS_CONTENT_LAUNCH_ERR_DENIED;
    }
}
int32_t NativeFiles::Dispatch(uint32_t owner,ProcessAddressSpace& space,uint32_t operation,
        uint32_t address,uint32_t bytes,bool contentAssetsOnly) {
    InterruptGuard guard;statistics.calls++;
    if (!owner||!store.Mounted()||(profile&&!profile->Mounted())) return GTOS_FILE_ERR_UNAVAILABLE;
    // After Snapshot audits the layout, reuse it under this interrupt guard.
    // File operations preserve the process mappings.
    switch (operation) {
    case GTOS_SYS_PROFILE_SPACE: {
        if (!profile||contentAssetsOnly) return GTOS_FILE_ERR_UNAVAILABLE;
        GtosProfileSpaceRequest request;int32_t error=Snapshot(space,address,bytes,request);if (error) return error;
        error=ReadPathWithCheckedLayout(space,request.path,request.path_bytes);if (error) return error;
        if (&PathStore(paths[0])!=profile) return GTOS_CONTENT_LAUNCH_ERR_DENIED;
        if (request.result_bytes!=sizeof(GtosProfileSpace)) return GTOS_FILE_ERR_INVALID;
        if (!space.CheckCopyRange(request.result,sizeof(GtosProfileSpace),true)) return GTOS_FILE_ERR_BAD_ADDRESS;
        FileStore::Space value;
        error=profile->MeasureSpace(value,bounce,sizeof(bounce));if (error) return error;
        const GtosProfileSpace result={GTOS_PROFILE_SPACE_VERSION,value.blockBytes,value.totalBlocks,value.availableBlocks};
        if (!space.CopyToUserWithCheckedLayout(request.result,&result,sizeof(result))) return GTOS_FILE_ERR_BAD_ADDRESS;
        ++statistics.profileQueries;
        statistics.profileTotalKiB=value.totalBlocks*(value.blockBytes/1024);
        statistics.profileFreeKiB=value.availableBlocks*(value.blockBytes/1024);
        return 0;
    }
    case GTOS_SYS_FILE_OPEN: {
        GtosFileOpenRequest request;int32_t error=Snapshot(space,address,bytes,request);if (error) return error;
        error=ReadPathWithCheckedLayout(space,request.path,request.path_bytes);if (error) return error;
        if (contentAssetsOnly&&(request.flags!=GTOS_FILE_READ||!ContentAsset(paths[0],false)))
            return GTOS_CONTENT_LAUNCH_ERR_DENIED;
        if (((request.flags&3)!=GTOS_FILE_READ||(request.flags&GTOS_FILE_CREATE))
            &&!CanModifyPath(paths[0])) return FileStore::ReadOnly;
        return PathStore(paths[0]).Open(owner,paths[0],request.flags);
    }
    case GTOS_SYS_FILE_READ:
    case GTOS_SYS_FILE_READ_AT:
    case GTOS_SYS_FILE_READ_BULK_AT:
    case GTOS_SYS_FILE_WRITE_AT:
    case GTOS_SYS_FILE_WRITE: {
        const bool bulk=operation==GTOS_SYS_FILE_READ_BULK_AT;
        if (bulk&&!bulkReadBuffer) return GTOS_FILE_ERR_VERSION;
        const bool positioned=bulk||operation==GTOS_SYS_FILE_READ_AT||operation==GTOS_SYS_FILE_WRITE_AT;
        const bool reading=bulk||operation==GTOS_SYS_FILE_READ||operation==GTOS_SYS_FILE_READ_AT;
        GtosFileTransferRequest request;
        int64_t offset=0;
        if (positioned) {
            GtosFilePositionedTransferRequest position;
            int32_t error=Snapshot(space,address,bytes,position);if (error) return error;
            request={position.version,position.handle,position.buffer,position.bytes};
            offset=Offset(position.offset_low,position.offset_high);
        } else {
            int32_t error=Snapshot(space,address,bytes,request);if (error) return error;
        }
        if (request.bytes>(bulk?GTOS_FILE_BULK_READ_LIMIT:GTOS_FILE_TRANSFER_LIMIT))
            return GTOS_FILE_ERR_TOO_LARGE;
        FileStore& target=HandleStore(request.handle);
        if (contentAssetsOnly && &target != &store) return GTOS_CONTENT_LAUNCH_ERR_DENIED;
        auto read=[&](void* buffer,uint32_t length) {
            return positioned?target.ReadFileAt(owner,request.handle,offset,buffer,length)
                :target.ReadFile(owner,request.handle,buffer,length);
        };
        auto write=[&](const void* buffer,uint32_t length) {
            return positioned?target.WriteFileAt(owner,request.handle,offset,buffer,length)
                :target.WriteFile(owner,request.handle,buffer,length);
        };
        int32_t error=reading?read(0,0):write(0,0);
        if (error) return error;
        if (!space.CheckCopyRange(request.buffer,request.bytes,reading)) return GTOS_FILE_ERR_BAD_ADDRESS;
        if (!request.bytes) return 0;
        if (!reading) {
            if (!space.CopyFromUserWithCheckedLayout(bounce,request.buffer,request.bytes)) return GTOS_FILE_ERR_BAD_ADDRESS;
            return write(bounce,request.bytes);
        }
        uint8_t* const input=bulk?*bulkReadBuffer:bounce;
        int32_t count=read(input,request.bytes);
        if (count<=0) return count;
        return space.CopyToUserWithCheckedLayout(request.buffer,input,count)?count:GTOS_FILE_ERR_BAD_ADDRESS;
    }
    case GTOS_SYS_FILE_SEEK: {
        GtosFileSeekRequest request;int32_t error=Snapshot(space,address,bytes,request);if (error) return error;
        const int64_t offset=Offset(request.offset_low,request.offset_high);
        FileStore& target=HandleStore(request.handle);
        if (contentAssetsOnly && &target != &store) return GTOS_CONTENT_LAUNCH_ERR_DENIED;
        return target.Seek(owner,request.handle,offset,request.whence);
    }
    case GTOS_SYS_FILE_STREAM_MODE: {
        GtosFileStreamModeRequest request;int32_t error=Snapshot(space,address,bytes,request);if (error) return error;
        if (contentAssetsOnly&&request.flags!=GTOS_FILE_READ) return GTOS_CONTENT_LAUNCH_ERR_DENIED;
        FileStore& target=HandleStore(request.handle);
        if (contentAssetsOnly && &target != &store) return GTOS_CONTENT_LAUNCH_ERR_DENIED;
        return target.ConfigureStream(owner,request.handle,request.flags);
    }
    case GTOS_SYS_FILE_CLOSE:
    case GTOS_SYS_FILE_SYNC:
    case GTOS_SYS_FILE_SIZE:
    case GTOS_SYS_FILE_DUP:
    case GTOS_SYS_FILE_TRY_LOCK:
    case GTOS_SYS_FILE_UNLOCK:
    case GTOS_SYS_FILE_DIR_REWIND: {
        GtosFileControlRequest request;int32_t error=Snapshot(space,address,bytes,request);if (error) return error;
        FileStore& target=HandleStore(request.handle);
        if (contentAssetsOnly && &target != &store) return GTOS_CONTENT_LAUNCH_ERR_DENIED;
        if (operation==GTOS_SYS_FILE_CLOSE) return target.Close(owner,request.handle);
        if (operation==GTOS_SYS_FILE_SYNC) return target.Sync(owner,request.handle);
        if (operation==GTOS_SYS_FILE_SIZE) return target.Size(owner,request.handle);
        if (operation==GTOS_SYS_FILE_DUP) return target.Duplicate(owner,request.handle);
        if (operation==GTOS_SYS_FILE_TRY_LOCK||operation==GTOS_SYS_FILE_UNLOCK)
            return target.SetExclusiveLock(owner,request.handle,operation==GTOS_SYS_FILE_TRY_LOCK);
        return target.RewindDirectory(owner,request.handle);
    }
    case GTOS_SYS_FILE_TRUNCATE: {
        GtosFileTruncateRequest request;int32_t error=Snapshot(space,address,bytes,request);if (error) return error;
        return HandleStore(request.handle).TruncateFile(owner,request.handle,request.bytes);
    }
    case GTOS_SYS_FILE_MKDIR:
    case GTOS_SYS_FILE_REMOVE:
    case GTOS_SYS_FILE_DIR_OPEN: {
        GtosFilePathRequest request;int32_t error=Snapshot(space,address,bytes,request);if (error) return error;
        error=ReadPathWithCheckedLayout(space,request.path,request.path_bytes);if (error) return error;
        if (operation!=GTOS_SYS_FILE_DIR_OPEN&&!CanModifyPath(paths[0])) return FileStore::ReadOnly;
        if (operation==GTOS_SYS_FILE_MKDIR) return PathStore(paths[0]).MakeDirectory(paths[0]);
        if (operation==GTOS_SYS_FILE_REMOVE) return PathStore(paths[0]).Remove(paths[0]);
        return PathStore(paths[0]).OpenDirectory(owner,paths[0]);
    }
    case GTOS_SYS_FILE_RENAME: {
        GtosFileRenameRequest request;int32_t error=Snapshot(space,address,bytes,request);if (error) return error;
        error=ReadPathWithCheckedLayout(space,request.old_path,request.old_bytes);if (error) return error;
        error=ReadPathWithCheckedLayout(space,request.new_path,request.new_bytes,1);if (error) return error;
        if (!CanModifyPath(paths[0])||!CanModifyPath(paths[1])) return FileStore::ReadOnly;
        return PathStore(paths[0]).Rename(paths[0],paths[1]);
    }
    case GTOS_SYS_FILE_REMOVE_TYPED: {
        GtosFileRemoveTypedRequest request;int32_t error=Snapshot(space,address,bytes,request);if (error) return error;
        if (request.type!=GTOS_FILE_TYPE_REGULAR&&request.type!=GTOS_FILE_TYPE_DIRECTORY) return GTOS_FILE_ERR_INVALID;
        error=ReadPathWithCheckedLayout(space,request.path,request.path_bytes);if (error) return error;
        if (!CanModifyPath(paths[0])) return FileStore::ReadOnly;
        FileStore::Info value={};error=PathStore(paths[0]).Stat(paths[0],value);if (error) return error;
        if (value.type!=request.type) return request.type==GTOS_FILE_TYPE_REGULAR?LFS_ERR_ISDIR:LFS_ERR_NOTDIR;
        return PathStore(paths[0]).Remove(paths[0]);
    }
    case GTOS_SYS_FILE_STAT: {
        GtosFileStatRequest request;int32_t error=Snapshot(space,address,bytes,request);if (error) return error;
        error=ReadPathWithCheckedLayout(space,request.path,request.path_bytes);if (error) return error;
        if (contentAssetsOnly&&!ContentAsset(paths[0],true)) return GTOS_CONTENT_LAUNCH_ERR_DENIED;
        if (request.result_bytes!=GTOS_FILE_INFO_BYTES) return GTOS_FILE_ERR_INVALID;
        if (!space.CheckCopyRange(request.result,sizeof(GtosFileInfo),true)) return GTOS_FILE_ERR_BAD_ADDRESS;
        FileStore::Info value={};error=PathStore(paths[0]).Stat(paths[0],value);if (error) return error;
        const GtosFileInfo result=Info(value);
        return space.CopyToUserWithCheckedLayout(request.result,&result,sizeof(result))?0:GTOS_FILE_ERR_BAD_ADDRESS;
    }
    case GTOS_SYS_FILE_DIR_READ:
    case GTOS_SYS_FILE_HANDLE_INFO: {
        GtosFileInfoRequest request;int32_t error=Snapshot(space,address,bytes,request);if (error) return error;
        if (request.result_bytes!=GTOS_FILE_INFO_BYTES) return GTOS_FILE_ERR_INVALID;
        if (!space.CheckCopyRange(request.result,sizeof(GtosFileInfo),true)) return GTOS_FILE_ERR_BAD_ADDRESS;
        FileStore::Info value={};
        FileStore& target=HandleStore(request.handle);
        if (contentAssetsOnly && &target != &store) return GTOS_CONTENT_LAUNCH_ERR_DENIED;
        const bool directory=operation==GTOS_SYS_FILE_DIR_READ;
        int32_t count=directory?target.ReadDirectory(owner,request.handle,value):target.HandleInfo(owner,request.handle,value);
        if (count<0||(directory&&!count)) return count;
        const GtosFileInfo result=Info(value);
        return space.CopyToUserWithCheckedLayout(request.result,&result,sizeof(result))?count:GTOS_FILE_ERR_BAD_ADDRESS;
    }
    default:return GTOS_ERR_UNSUPPORTED;
    }
}
int32_t NativeFiles::MoveRegularHandle(uint32_t owner,uint32_t handle,uint32_t to) {
    return HandleStore(handle).MoveRegularHandle(owner,handle,to);
}
void NativeFiles::CloseHandle(uint32_t owner,uint32_t handle) {
    HandleStore(handle).Close(owner,handle);
}
void NativeFiles::ReclaimOwner(uint32_t owner) {
    InterruptGuard guard;statistics.reclaims++;
    statistics.lastReclaimError=0;
    // An unmounted store cannot retain handles: Unmount refuses open slots.
    // No filesystem resource exists to close, and no disk access is needed.
    if (!store.Mounted()) return;
    const FileStore::ReclaimResult result=store.Reclaim(owner);
    const FileStore::ReclaimResult profileResult=profile&&profile->Mounted()
        ?profile->Reclaim(owner):FileStore::ReclaimResult{};
    statistics.released+=result.released+profileResult.released;
    statistics.lastReclaimError=result.error?result.error:profileResult.error;
    if (statistics.lastReclaimError) statistics.reclaimFailures++;
}
NativeFileStatistics NativeFiles::Statistics() const { InterruptGuard guard;return statistics; }
