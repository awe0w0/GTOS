#ifndef GTOS_STORAGE_FILESTORE_H
#define GTOS_STORAGE_FILESTORE_H
#include <storage/blockdevice.h>
#include <storage/content_volume_layout.h>
#include <storage/littlefs_port.h>
#include <storage/littlefs/lfs.h>
#undef memcpy
#undef memset
#undef memcmp
#undef strchr
#undef strcpy
#undef strspn
#undef strcspn
namespace gtos { namespace storage {
// BSP-only, serialized with IF guards. Not an SMP/threaded filesystem.
// The identified device and its exclusively owned volume must outlive Mount.
class FileStore {
public:
    enum { SectorSize=512, BlockSize=4096, SectorsPerBlock=8, MaximumHandles=64, BrowserMaximumHandles=256, PathLimit=512 };
    enum Error { Busy=-16, TooManyHandles=-24, ReadOnly=-30, Overflow=-75 };
    enum OpenFlag { Read=1, Write=2, ReadWrite=3, Create=0x100, Exclusive=0x200, Truncate=0x400, Append=0x800, Temporary=0x1000, Locked=0x2000 };
    struct Info { uint32_t type,size;char name[256]; };
    struct Space { uint32_t blockBytes,totalBlocks,availableBlocks; };
    struct ReclaimResult { uint32_t released;int32_t error; };
    struct AllocationLookahead { uint8_t bytes[32*1024]; };
    enum HandleStream { NormalHandles, OddHandles, EvenHandles };
    struct BlockCaches {
        uint32_t blockBytes;
        uint8_t* buffer;
        uint32_t length;
    };
    static constexpr uint32_t BlockCacheBytes(uint32_t blockBytes, uint32_t handles=MaximumHandles) {
        return (handles+2)*blockBytes;
    }
private:
    friend struct FileStoreDescriptorFixture;
    struct Resource {
        uint32_t references,mode,kind;
        bool locked,lifetimeLock;
        lfs_file_t file;
        lfs_dir_t directory;
        lfs_file_config config;
        uint8_t cache[SectorSize];
    };
    struct Slot { uint32_t owner,handle;Resource* resource; };
public:
    class BrowserHandles {
        friend class FileStore;
        Slot slots[BrowserMaximumHandles];
        Resource resources[BrowserMaximumHandles];
    };
private:
    BlockDevice* disk;
    uint32_t firstSector,volumeSectors,nextHandle;
    const uint32_t handleStride;
    bool mounted,readOnly;
    lfs_t filesystem;
    lfs_config config;
    uint8_t* fileCaches;
    uint8_t readCache[SectorSize],progCache[SectorSize],lookahead[128],eraseCache[BlockSize];
    Slot localSlots[MaximumHandles];
    Resource localResources[MaximumHandles];
    Slot* const slots;
    Resource* const resources;
    const uint32_t handleLimit;
    FileStore(const FileStore&);
    FileStore& operator=(const FileStore&);
    int32_t Configure(BlockDevice* device,uint32_t first,uint32_t sectors,bool protect,const BlockCaches* caches);
    static int32_t ValidPath(const char* path);
    Slot* FindSlot(uint32_t owner,uint32_t handle);
    Resource* Find(uint32_t owner,uint32_t handle,uint32_t kind=0);
    Slot* FreeSlot();
    Resource* FreeResource();
    bool LockConflict(const Resource& resource) const;
    int32_t CloseSlot(Slot& slot);
    static bool ValidRegion(const lfs_config* cfg,lfs_block_t block,lfs_off_t off,lfs_size_t size,const void* buffer);
    static int ReadBlock(const lfs_config* cfg,lfs_block_t block,lfs_off_t off,void* buffer,lfs_size_t size);
    static int ProgBlock(const lfs_config* cfg,lfs_block_t block,lfs_off_t off,const void* buffer,lfs_size_t size);
    static int EraseBlock(const lfs_config* cfg,lfs_block_t block);
    static int SyncBlock(const lfs_config* cfg);
    static void CopyInfo(Info& to,const lfs_info& from);
public:
    // An expanded table belongs exclusively to this store and must outlive it.
    explicit FileStore(BrowserHandles* browserHandles=nullptr,HandleStream stream=NormalHandles);
    uint32_t RequiredBlockCacheBytes(uint32_t blockBytes) const { return BlockCacheBytes(blockBytes,handleLimit); }
    // Never formats implicitly. Format is an explicit destructive operation.
    int32_t Format(BlockDevice* device,uint32_t first,uint32_t sectors,const BlockCaches* caches=nullptr);
    // An optional allocation bitmap belongs exclusively to this mount and
    // must outlive it. A full bitmap avoids another traversal per small window.
    // Optional block-sized buffers belong to this mount for its entire lifetime.
    // Without them, the existing 4 KiB volume uses sector-sized caches.
    int32_t Mount(BlockDevice* device,uint32_t first,uint32_t sectors,bool protect=false,
                  AllocationLookahead* allocation=nullptr,const BlockCaches* caches=nullptr);
    int32_t Unmount();
    bool Mounted() const { return mounted; }
    uint32_t OpenCount() const;
    int32_t MeasureSpace(Space& result,uint8_t* bitmap,uint32_t bytes);
    int32_t Open(uint32_t owner,const char* path,uint32_t flags);
    int32_t OpenDirectory(uint32_t owner,const char* path);
    int32_t Duplicate(uint32_t owner,uint32_t handle);
    int32_t SetExclusiveLock(uint32_t owner,uint32_t handle,bool acquire);
    int32_t MoveRegularHandle(uint32_t owner,uint32_t handle,uint32_t to);
    int32_t ConfigureStream(uint32_t owner,uint32_t handle,uint32_t flags);
    int32_t Close(uint32_t owner,uint32_t handle);
    ReclaimResult Reclaim(uint32_t owner);
    int32_t ReadFile(uint32_t owner,uint32_t handle,void* buffer,uint32_t size);
    int32_t WriteFile(uint32_t owner,uint32_t handle,const void* buffer,uint32_t size);
    int32_t ReadFileAt(uint32_t owner,uint32_t handle,int64_t offset,void* buffer,uint32_t size);
    int32_t WriteFileAt(uint32_t owner,uint32_t handle,int64_t offset,const void* buffer,uint32_t size);
    int32_t Seek(uint32_t owner,uint32_t handle,int64_t offset,uint32_t whence);
    int32_t Size(uint32_t owner,uint32_t handle);
    int32_t TruncateFile(uint32_t owner,uint32_t handle,uint32_t size);
    int32_t Sync(uint32_t owner,uint32_t handle);
    int32_t ReadDirectory(uint32_t owner,uint32_t handle,Info& info);
    int32_t RewindDirectory(uint32_t owner,uint32_t handle);
    int32_t Stat(const char* path,Info& info);
    int32_t HandleInfo(uint32_t owner,uint32_t handle,Info& info);
    int32_t MakeDirectory(const char* path);
    int32_t Remove(const char* path);
    int32_t Rename(const char* from,const char* to);
};
} }
#endif
