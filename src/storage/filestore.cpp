#include <storage/filestore.h>
#include <memory/criticalsection.h>
using namespace gtos::storage;
using gtos::memory::InterruptGuard;
FileStore::FileStore(BrowserHandles* browserHandles,HandleStream stream)
    :disk(0),firstSector(0),volumeSectors(0),nextHandle(stream==EvenHandles?2:1),
     handleStride(stream==NormalHandles?1:2),mounted(false),readOnly(false),fileCaches(nullptr),
     slots(browserHandles?browserHandles->slots:localSlots),
     resources(browserHandles?browserHandles->resources:localResources),
     handleLimit(browserHandles?BrowserMaximumHandles:MaximumHandles) {
    gtos_lfs_memset(&filesystem,0,sizeof(filesystem));gtos_lfs_memset(&config,0,sizeof(config));
    gtos_lfs_memset(slots,0,handleLimit*sizeof(*slots));
    gtos_lfs_memset(resources,0,handleLimit*sizeof(*resources));
    gtos_lfs_memset(eraseCache,255,sizeof(eraseCache));
}
int32_t FileStore::Configure(BlockDevice* device,uint32_t first,uint32_t sectors,bool protect,const BlockCaches* caches) {
    const uint32_t blockBytes=caches?caches->blockBytes:(uint32_t)BlockSize;
    if (blockBytes!=BlockSize&&blockBytes!=GTOS_CONTENT_VOLUME_LARGE_BLOCK_BYTES
        &&blockBytes!=GTOS_CONTENT_VOLUME_128K_BLOCK_BYTES) return LFS_ERR_INVAL;
    const uint32_t blockSectors=blockBytes/SectorSize;
    const uint32_t cacheBytes=RequiredBlockCacheBytes(blockBytes);
    if (caches&&(!caches->buffer||caches->length<cacheBytes
        ||cacheBytes>~(__UINTPTR_TYPE__)0-(__UINTPTR_TYPE__)caches->buffer)) return LFS_ERR_INVAL;
    if (!device||first%SectorsPerBlock||sectors%blockSectors||sectors<2*blockSectors
        ||first>device->SectorCount()||sectors>device->SectorCount()-first) return LFS_ERR_INVAL;
    disk=device;firstSector=first;volumeSectors=sectors;readOnly=protect;
    gtos_lfs_memset(&filesystem,0,sizeof(filesystem));gtos_lfs_memset(&config,0,sizeof(config));
    config.context=this;config.read=ReadBlock;config.prog=ProgBlock;config.erase=EraseBlock;config.sync=SyncBlock;
    config.read_size=SectorSize;config.prog_size=SectorSize;config.block_size=blockBytes;
    config.block_count=sectors/blockSectors;config.block_cycles=500;config.cache_size=SectorSize;
    config.lookahead_size=sizeof(lookahead);config.read_buffer=readCache;config.prog_buffer=progCache;
    config.lookahead_buffer=lookahead;
    if (caches) {
        // The CTZ links can leave file data unaligned. Buffer the block so its
        // following data can still be fetched or programmed as a single transfer.
        config.cache_size=blockBytes;
        config.read_buffer=caches->buffer;
        config.prog_buffer=caches->buffer+blockBytes;
    }
    return 0;
}
bool FileStore::ValidRegion(const lfs_config* cfg,lfs_block_t block,lfs_off_t off,lfs_size_t size,const void* buffer) {
    return cfg&&cfg->context&&block<cfg->block_count&&off<=cfg->block_size&&size<=cfg->block_size-off
        &&off%SectorSize==0&&size%SectorSize==0&&(!size||buffer);
}
int FileStore::ReadBlock(const lfs_config* cfg,lfs_block_t block,lfs_off_t off,void* buffer,lfs_size_t size) {
    if (!ValidRegion(cfg,block,off,size,buffer)) return LFS_ERR_INVAL;
    FileStore* self=(FileStore*)cfg->context;
    uint32_t start=self->firstSector+block*(cfg->block_size/SectorSize)+off/SectorSize;
    if (size&&!self->disk->ReadSectors(start,size/SectorSize,(uint8_t*)buffer)) return LFS_ERR_IO;
    return 0;
}
int FileStore::ProgBlock(const lfs_config* cfg,lfs_block_t block,lfs_off_t off,const void* buffer,lfs_size_t size) {
    if (!ValidRegion(cfg,block,off,size,buffer)) return LFS_ERR_INVAL;
    FileStore* self=(FileStore*)cfg->context;if (self->readOnly) return ReadOnly;
    uint32_t start=self->firstSector+block*(cfg->block_size/SectorSize)+off/SectorSize;
    if (size&&!self->disk->WriteSectors(start,size/SectorSize,(const uint8_t*)buffer)) return LFS_ERR_IO;
    return 0;
}
int FileStore::EraseBlock(const lfs_config* cfg,lfs_block_t block) {
    if (!cfg||!ValidRegion(cfg,block,0,cfg->block_size,cfg)) return LFS_ERR_INVAL;
    FileStore* self=(FileStore*)cfg->context;if (self->readOnly) return ReadOnly;
    // LittleFS leaves erased bytes undefined. Devices that allow overwrites
    // can program directly, with the same copy-on-write and sync boundaries.
    if (self->disk->CanOverwriteSectors()) return 0;
    const uint32_t blockSectors=cfg->block_size/SectorSize;
    const uint32_t first=self->firstSector+block*blockSectors;
    for (uint32_t offset=0;offset<blockSectors;offset+=SectorsPerBlock)
        if (!self->disk->WriteSectors(first+offset,SectorsPerBlock,self->eraseCache)) return LFS_ERR_IO;
    return 0;
}
int FileStore::SyncBlock(const lfs_config* cfg) {
    FileStore* self=(FileStore*)cfg->context;
    if (self->readOnly) return 0;
    return self->disk->Flush()?0:LFS_ERR_IO;
}
int32_t FileStore::Format(BlockDevice* device,uint32_t first,uint32_t sectors,const BlockCaches* caches) {
    InterruptGuard guard;if (mounted) return Busy;
    int32_t error=Configure(device,first,sectors,false,caches);if (error) return error;
    return lfs_format(&filesystem,&config);
}
int32_t FileStore::Mount(BlockDevice* device,uint32_t first,uint32_t sectors,bool protect,
                         AllocationLookahead* allocation,const BlockCaches* caches) {
    InterruptGuard guard;if (mounted) return Busy;
    int32_t error=Configure(device,first,sectors,protect,caches);if (error) return error;
    if (allocation) {
        const uint32_t needed=(config.block_count+7)/8;
        config.lookahead_size=needed<sizeof(allocation->bytes)?needed:sizeof(allocation->bytes);
        config.lookahead_buffer=allocation->bytes;
    }
    error=lfs_mount(&filesystem,&config);
    mounted=error==0;
    fileCaches=mounted&&caches?caches->buffer+2*config.cache_size:nullptr;
    return error;
}
uint32_t FileStore::OpenCount() const {
    InterruptGuard guard;uint32_t count=0;
    for (uint32_t i=0;i<handleLimit;i++) if (slots[i].handle) count++;
    return count;
}
int32_t FileStore::MeasureSpace(Space& result,uint8_t* bitmap,uint32_t bytes) {
    InterruptGuard guard;
    if (!mounted) return LFS_ERR_BADF;
    const uint32_t blocks=config.block_count,needed=(blocks+7)/8;
    if (!bitmap||bytes<needed) return LFS_ERR_INVAL;
    // Open files and committed data can share CTZ blocks. Count each once,
    // without disturbing the allocator's lookahead or any user file cursor.
    struct Usage { uint8_t* map;uint32_t count,used; } usage={bitmap,blocks,0};
    gtos_lfs_memset(bitmap,0,needed);
    const int32_t error=lfs_fs_traverse(&filesystem,[](void* data,lfs_block_t block)->int {
        Usage& usage=*static_cast<Usage*>(data);
        if (block>=usage.count) return LFS_ERR_CORRUPT;
        uint8_t& byte=usage.map[block/8];
        const uint8_t mask=1U<<(block%8);
        if (!(byte&mask)) { byte|=mask;++usage.used; }
        return 0;
    },&usage);
    if (error) return error;
    result={config.block_size,blocks,readOnly?0U:blocks-usage.used};
    return 0;
}
int32_t FileStore::Unmount() {
    InterruptGuard guard;if (!mounted) return LFS_ERR_BADF;
    if (OpenCount()) return Busy;
    int32_t error=lfs_unmount(&filesystem);
    if (!error) {
        mounted=false;
        fileCaches=nullptr;
    }
    return error;
}
int32_t FileStore::ValidPath(const char* path) {
    if (!path||!path[0]) return LFS_ERR_INVAL;
    for (uint32_t i=0;i<PathLimit;i++) if (!path[i]) return 0;
    return LFS_ERR_NAMETOOLONG;
}
FileStore::Slot* FileStore::FindSlot(uint32_t owner,uint32_t handle) {
    if (!mounted||!owner||!handle) return 0;
    for (uint32_t i=0;i<handleLimit;i++)
        if (slots[i].handle==handle&&slots[i].owner==owner) return slots+i;
    return 0;
}
FileStore::Resource* FileStore::Find(uint32_t owner,uint32_t handle,uint32_t kind) {
    Slot* slot=FindSlot(owner,handle);
    return slot&&(!kind||slot->resource->kind==kind)?slot->resource:0;
}
FileStore::Slot* FileStore::FreeSlot() {
    for (uint32_t i=0;i<handleLimit;i++) if (!slots[i].handle) return slots+i;
    return 0;
}
FileStore::Resource* FileStore::FreeResource() {
    for (uint32_t i=0;i<handleLimit;i++) if (!resources[i].references) return resources+i;
    return 0;
}
namespace {
    bool SameRegularFile(const lfs_file_t& a,const lfs_file_t& b) {
        const lfs_block_t invalid=(lfs_block_t)-1;
        return a.id==b.id&&a.m.pair[0]!=invalid&&a.m.pair[1]!=invalid
            &&b.m.pair[0]!=invalid&&b.m.pair[1]!=invalid
            &&(a.m.pair[0]==b.m.pair[0]||a.m.pair[0]==b.m.pair[1]
               ||a.m.pair[1]==b.m.pair[0]||a.m.pair[1]==b.m.pair[1]);
    }
}
bool FileStore::LockConflict(const Resource& resource) const {
    for (uint32_t i=0;i<handleLimit;i++) {
        const Resource& other=resources[i];
        if (&other!=&resource&&other.references&&other.locked&&SameRegularFile(resource.file,other.file))
            return true;
    }
    return false;
}
int32_t FileStore::SetExclusiveLock(uint32_t owner,uint32_t handle,bool acquire) {
    InterruptGuard guard;
    Resource* resource=Find(owner,handle,LFS_TYPE_REG);
    if (!resource) return LFS_ERR_BADF;
    if (resource->lifetimeLock) return acquire?0:LFS_ERR_INVAL;
    if (resource->locked==acquire) return 0;
    if (acquire) {
        if (resource->file.flags&LFS_O_APPEND) return LFS_ERR_INVAL;
        if (LockConflict(*resource)) return Busy;
    }
    resource->locked=acquire;
    return 0;
}
int32_t FileStore::Open(uint32_t owner,const char* path,uint32_t flags) {
    InterruptGuard guard;if (!mounted||!owner) return LFS_ERR_BADF;
    int32_t error=ValidPath(path);if (error) return error;
    uint32_t access=flags&3;
    if (!access||(flags&~(3U|Create|Exclusive|Truncate|Append|Temporary|Locked))
        ||((flags&Exclusive)&&!(flags&Create))||((flags&(Truncate|Append))&&access==Read)) return LFS_ERR_INVAL;
    if ((flags&Temporary)&&flags!=(ReadWrite|Create|Exclusive|Temporary)) return LFS_ERR_INVAL;
    if ((flags&Locked)&&(flags&(Truncate|Append))) return LFS_ERR_INVAL;
    if (readOnly&&(access!=Read||(flags&Create))) return ReadOnly;
    if (nextHandle>0x7FFFFFFFU) return Overflow;
    Slot* slot=FreeSlot();if (!slot) return TooManyHandles;
    Resource* resource=FreeResource();if (!resource) return TooManyHandles;
    gtos_lfs_memset(resource,0,sizeof(*resource));
    resource->config.buffer=fileCaches?fileCaches+(resource-resources)*config.cache_size:resource->cache;
    error=lfs_file_opencfg(&filesystem,&resource->file,path,flags&~(Temporary|Locked),&resource->config);if (error) return error;
    if (flags&Locked) {
        if (LockConflict(*resource)) {
            error=lfs_file_close(&filesystem,&resource->file);
            return error?error:Busy;
        }
        resource->locked=resource->lifetimeLock=true;
    }
    resource->references=1;resource->mode=access;resource->kind=LFS_TYPE_REG;
    slot->owner=owner;slot->handle=nextHandle;nextHandle+=handleStride;slot->resource=resource;
    if (flags&Temporary) {
        // Keep creation and unlink in this same IF-clear BSP operation. The
        // live LittleFS file stays on its allocation list until close/reap.
        error=lfs_remove(&filesystem,path);
        if (error) { CloseSlot(*slot);return error; }
    }
    if (flags&Truncate) {
        // Opening with truncation must expose the empty file to other handles
        // before any later user-space buffered write is flushed.
        error=Sync(owner,slot->handle);
        if (error) { CloseSlot(*slot);return error; }
    }
    return slot->handle;
}
int32_t FileStore::OpenDirectory(uint32_t owner,const char* path) {
    InterruptGuard guard;if (!mounted||!owner) return LFS_ERR_BADF;
    int32_t error=ValidPath(path);if (error) return error;
    if (nextHandle>0x7FFFFFFFU) return Overflow;
    Slot* slot=FreeSlot();if (!slot) return TooManyHandles;
    Resource* resource=FreeResource();if (!resource) return TooManyHandles;
    gtos_lfs_memset(resource,0,sizeof(*resource));
    error=lfs_dir_open(&filesystem,&resource->directory,path);if (error) return error;
    resource->references=1;resource->kind=LFS_TYPE_DIR;
    slot->owner=owner;slot->handle=nextHandle;nextHandle+=handleStride;slot->resource=resource;return slot->handle;
}
int32_t FileStore::Duplicate(uint32_t owner,uint32_t handle) {
    InterruptGuard guard;Slot* original=FindSlot(owner,handle);if (!original) return LFS_ERR_BADF;
    if (nextHandle>0x7FFFFFFFU) return Overflow;
    Slot* slot=FreeSlot();if (!slot) return TooManyHandles;
    slot->owner=owner;slot->handle=nextHandle;nextHandle+=handleStride;slot->resource=original->resource;
    slot->resource->references++;return slot->handle;
}
int32_t FileStore::MoveRegularHandle(uint32_t owner,uint32_t handle,uint32_t to) {
    InterruptGuard guard;
    if (!owner||!to) return LFS_ERR_INVAL;
    Slot* slot=FindSlot(owner,handle);
    if (!slot||slot->resource->kind!=LFS_TYPE_REG) return LFS_ERR_BADF;
    slot->owner=to;
    return handle;
}
int32_t FileStore::ConfigureStream(uint32_t owner,uint32_t handle,uint32_t flags) {
    InterruptGuard guard;
    const uint32_t access=flags&ReadWrite;
    if (!access||(flags&~(ReadWrite|Append))||((flags&Append)&&!(access&Write)))
        return LFS_ERR_INVAL;
    Resource* resource=Find(owner,handle,LFS_TYPE_REG);
    if (!resource||(resource->mode&access)!=access) return LFS_ERR_BADF;
    if (flags&Append) {
        if (resource->locked) return LFS_ERR_INVAL;
        resource->file.flags|=LFS_O_APPEND;
    }
    return 0;
}
namespace {
    template<typename Resource> void RefreshReaders(Resource* resources,uint32_t count,const Resource& writer) {
        const lfs_block_t invalid=(lfs_block_t)-1;
        for (uint32_t i=0;i<count;i++) {
            Resource& reader=resources[i];
            if (!reader.references||reader.kind!=LFS_TYPE_REG||reader.mode!=FileStore::Read
                ||!SameRegularFile(reader.file,writer.file)) continue;
            // A committed version replaces each read cache, retaining its cursor.
            reader.file.ctz=writer.file.ctz;
            reader.file.flags=(reader.file.flags&~(LFS_F_READING|LFS_F_DUSTY|LFS_F_INLINE))
                |(writer.file.flags&LFS_F_INLINE);
            reader.file.block=invalid;reader.file.off=0;
            reader.file.cache.block=invalid;reader.file.cache.off=0;reader.file.cache.size=0;
            if (reader.file.flags&LFS_F_INLINE) {
                gtos_lfs_memcpy(reader.file.cache.buffer,writer.file.cache.buffer,writer.file.ctz.size);
                reader.file.cache.block=(lfs_block_t)-2;
                reader.file.cache.size=writer.file.ctz.size;
            }
        }
    }
}
int32_t FileStore::CloseSlot(Slot& slot) {
    Resource& resource=*slot.resource;
    slot.handle=0;slot.owner=0;slot.resource=0;
    if (--resource.references) return 0;
    const bool changed=resource.kind==LFS_TYPE_REG&&resource.mode!=Read
        &&(resource.file.flags&(LFS_F_DIRTY|LFS_F_WRITING));
    int32_t error=resource.kind==LFS_TYPE_REG?lfs_file_close(&filesystem,&resource.file):lfs_dir_close(&filesystem,&resource.directory);
    if (!error&&changed) RefreshReaders(resources,handleLimit,resource);
    // Upstream close unlinks even after sync failure; always invalidate the handle.
    resource.kind=0;resource.mode=0;return error;
}
int32_t FileStore::Close(uint32_t owner,uint32_t handle) {
    InterruptGuard guard;Slot* slot=FindSlot(owner,handle);return slot?CloseSlot(*slot):LFS_ERR_BADF;
}
FileStore::ReclaimResult FileStore::Reclaim(uint32_t owner) {
    InterruptGuard guard;ReclaimResult result={0,0};
    if (!mounted||!owner) { result.error=LFS_ERR_BADF;return result; }
    for (uint32_t i=0;i<handleLimit;i++) if (slots[i].handle&&slots[i].owner==owner) {
        int32_t error=CloseSlot(slots[i]);result.released++;
        if (error&&!result.error) result.error=error;
    }
    return result;
}
int32_t FileStore::ReadFile(uint32_t owner,uint32_t handle,void* buffer,uint32_t size) {
    InterruptGuard guard;Resource* slot=Find(owner,handle,LFS_TYPE_REG);
    if (!slot||slot->mode==Write) return LFS_ERR_BADF;
    if ((!buffer&&size)||size>0x7FFFFFFFU) return LFS_ERR_INVAL;
    if (!size) return 0;
    return lfs_file_read(&filesystem,&slot->file,buffer,size);
}
int32_t FileStore::WriteFile(uint32_t owner,uint32_t handle,const void* buffer,uint32_t size) {
    InterruptGuard guard;Resource* slot=Find(owner,handle,LFS_TYPE_REG);
    if (!slot||slot->mode==Read) return LFS_ERR_BADF;
    if (readOnly) return ReadOnly;
    if ((!buffer&&size)||size>0x7FFFFFFFU) return LFS_ERR_INVAL;
    if (!size) return 0;
    if (slot->file.flags&LFS_O_APPEND) {
        // LittleFS only advances an append cursor below EOF. A caller can
        // seek past EOF; native append must still write at the actual end.
        int32_t end=lfs_file_seek(&filesystem,&slot->file,0,LFS_SEEK_END);
        if (end<0) return end;
    }
    return lfs_file_write(&filesystem,&slot->file,buffer,size);
}
namespace {
    template<class Transfer>
    int32_t TransferAt(lfs_t& filesystem,lfs_file_t& file,int64_t offset,uint32_t size,Transfer transfer) {
        if (offset<0) return LFS_ERR_INVAL;
        if (offset>0x7FFFFFFF) return FileStore::Overflow;
        if (!size) return 0;
        int32_t saved=lfs_file_tell(&filesystem,&file);
        if (saved<0) return saved;
        int32_t position=lfs_file_seek(&filesystem,&file,(int32_t)offset,LFS_SEEK_SET);
        if (position<0) return position;
        int32_t result=transfer();
        int32_t restored=lfs_file_seek(&filesystem,&file,saved,LFS_SEEK_SET);
        return result<0?result:restored<0?restored:result;
    }
}
int32_t FileStore::ReadFileAt(uint32_t owner,uint32_t handle,int64_t offset,void* buffer,uint32_t size) {
    InterruptGuard guard;Resource* slot=Find(owner,handle,LFS_TYPE_REG);
    if (!slot||slot->mode==Write) return LFS_ERR_BADF;
    if ((!buffer&&size)||size>0x7FFFFFFFU) return LFS_ERR_INVAL;
    return TransferAt(filesystem,slot->file,offset,size,[&] {
        // Restoring the shared cursor can discard speculative data. Fetch
        // only the requested sectors on the large-block resource volume.
        return lfs_file_read_with_readahead(&filesystem,&slot->file,buffer,size,config.block_size==BlockSize);
    });
}
int32_t FileStore::WriteFileAt(uint32_t owner,uint32_t handle,int64_t offset,const void* buffer,uint32_t size) {
    InterruptGuard guard;Resource* slot=Find(owner,handle,LFS_TYPE_REG);
    if (!slot||slot->mode==Read) return LFS_ERR_BADF;
    if (readOnly) return ReadOnly;
    if ((!buffer&&size)||size>0x7FFFFFFFU) return LFS_ERR_INVAL;
    if (slot->file.flags&LFS_O_APPEND) return WriteFile(owner,handle,buffer,size);
    return TransferAt(filesystem,slot->file,offset,size,[&] {
        return lfs_file_write(&filesystem,&slot->file,buffer,size);
    });
}
int32_t FileStore::Seek(uint32_t owner,uint32_t handle,int64_t offset,uint32_t whence) {
    InterruptGuard guard;Resource* slot=Find(owner,handle,LFS_TYPE_REG);if (!slot) return LFS_ERR_BADF;
    if (whence>2) return LFS_ERR_INVAL;
    int32_t origin=whence==1?lfs_file_tell(&filesystem,&slot->file):whence==2?lfs_file_size(&filesystem,&slot->file):0;
    if (origin<0) return origin;
    // Test before addition, including INT64_MIN/MAX, to avoid signed overflow.
    if (offset<-(int64_t)origin) return LFS_ERR_INVAL;
    if (offset>(int64_t)0x7FFFFFFF-origin) return Overflow;
    return lfs_file_seek(&filesystem,&slot->file,(int32_t)(origin+offset),LFS_SEEK_SET);
}
int32_t FileStore::Size(uint32_t owner,uint32_t handle) {
    InterruptGuard guard;Resource* slot=Find(owner,handle,LFS_TYPE_REG);
    return slot?lfs_file_size(&filesystem,&slot->file):LFS_ERR_BADF;
}
int32_t FileStore::TruncateFile(uint32_t owner,uint32_t handle,uint32_t size) {
    InterruptGuard guard;Resource* slot=Find(owner,handle,LFS_TYPE_REG);
    if (!slot||slot->mode==Read) return LFS_ERR_BADF;
    if (readOnly) return ReadOnly;
    if (size>0x7FFFFFFFU) return LFS_ERR_FBIG;
    return lfs_file_truncate(&filesystem,&slot->file,size);
}
int32_t FileStore::Sync(uint32_t owner,uint32_t handle) {
    InterruptGuard guard;Resource* slot=Find(owner,handle,LFS_TYPE_REG);
    if (!slot) return LFS_ERR_BADF;
    const bool changed=slot->mode!=Read&&(slot->file.flags&(LFS_F_DIRTY|LFS_F_WRITING));
    int32_t error=lfs_file_sync(&filesystem,&slot->file);
    if (!error&&changed) RefreshReaders(resources,handleLimit,*slot);
    return error;
}
void FileStore::CopyInfo(Info& to,const lfs_info& from) {
    to.type=from.type;to.size=from.size;gtos_lfs_memcpy(to.name,from.name,sizeof(to.name));
}
int32_t FileStore::ReadDirectory(uint32_t owner,uint32_t handle,Info& info) {
    InterruptGuard guard;Resource* slot=Find(owner,handle,LFS_TYPE_DIR);if (!slot) return LFS_ERR_BADF;
    lfs_info value={};int32_t result=lfs_dir_read(&filesystem,&slot->directory,&value);
    if (result>0) CopyInfo(info,value);
    return result;
}
int32_t FileStore::RewindDirectory(uint32_t owner,uint32_t handle) {
    InterruptGuard guard;Resource* slot=Find(owner,handle,LFS_TYPE_DIR);
    return slot?lfs_dir_rewind(&filesystem,&slot->directory):LFS_ERR_BADF;
}
int32_t FileStore::Stat(const char* path,Info& info) {
    InterruptGuard guard;if (!mounted) return LFS_ERR_BADF;
    int32_t error=ValidPath(path);if (error) return error;
    lfs_info value={};error=lfs_stat(&filesystem,path,&value);if (!error) CopyInfo(info,value);return error;
}
int32_t FileStore::MakeDirectory(const char* path) {
    InterruptGuard guard;if (!mounted) return LFS_ERR_BADF;
    int32_t error=ValidPath(path);if (error) return error;
    if (readOnly) return ReadOnly;
    return lfs_mkdir(&filesystem,path);
}
int32_t FileStore::Remove(const char* path) {
    InterruptGuard guard;if (!mounted) return LFS_ERR_BADF;
    int32_t error=ValidPath(path);if (error) return error;
    if (readOnly) return ReadOnly;
    return lfs_remove(&filesystem,path);
}
int32_t FileStore::Rename(const char* from,const char* to) {
    InterruptGuard guard;if (!mounted) return LFS_ERR_BADF;
    int32_t error=ValidPath(from);if (error) return error;
    error=ValidPath(to);if (error) return error;
    if (readOnly) return ReadOnly;
    return lfs_rename(&filesystem,from,to);
}
int32_t FileStore::HandleInfo(uint32_t owner,uint32_t handle,Info& info) {
    InterruptGuard guard;Resource* slot=Find(owner,handle);if (!slot) return LFS_ERR_BADF;
    const int32_t size=slot->kind==LFS_TYPE_REG?lfs_file_size(&filesystem,&slot->file):0;
    if (size<0) return size;
    Info value={};value.type=slot->kind;value.size=size;info=value;return 0;
}
