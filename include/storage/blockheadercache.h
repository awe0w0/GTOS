#ifndef GTOS_STORAGE_BLOCKHEADERCACHE_H
#define GTOS_STORAGE_BLOCKHEADERCACHE_H
#include <storage/filestore.h>
namespace gtos { namespace storage {
// Cache LittleFS block headers (CTZ links) and, optionally, hot file data.
// FileStore serializes access. The device must be exclusively owned by this
// volume, including writes. Writes and flushes still reach the device directly.
class BlockHeaderCache : public BlockDevice {
    enum { Entries = 128 };
    static const uint32_t Empty = 0xFFFFFFFFU;
    struct Entry {
        uint32_t sector;
        uint8_t bytes[FileStore::SectorSize];
    };
    struct Tag {
        uint64_t valid;
        uint32_t block;
    };
public:
    // Optional mount-owned storage for the browser's large, read-only volume.
    // Keep the regular cache small for profiles and other FileStore users.
    struct AssetHeaders { Entry slots[1024]; };
    template<uint32_t Count,uint32_t Sectors>
    struct ReadCache {
        static_assert(Count && Sectors && Sectors<=64,"one validity bit per sector");
        Tag tags[Count];
        uint8_t bytes[Count*Sectors*FileStore::SectorSize];
    };
private:
    BlockDevice& device;
    const uint32_t sectorsPerBlock;
    const uint32_t firstSector;
    Entry entries[Entries];
    AssetHeaders* assets=nullptr;
    Tag* tags=nullptr;
    uint8_t* bytes=nullptr;
    uint32_t slots=0;

    void Clear() {
        for (uint32_t i=0;i<slots;i++) tags[i].valid=0;
        if (assets) {
            for (auto& entry:assets->slots) entry.sector=Empty;
        } else {
            for (auto& entry:entries) entry.sector=Empty;
        }
    }
    template<uint32_t Count>
    static Entry* Slot(Entry (&table)[Count],uint32_t block) {
        return &table[(block^(block/Count))%Count];
    }
    Entry* Find(uint32_t sector) {
        if (sector<firstSector||!sectorsPerBlock||(sector-firstSector)%sectorsPerBlock) return 0;
        const uint32_t block=(sector-firstSector)/sectorsPerBlock;
        return assets?Slot(assets->slots,block):Slot(entries,block);
    }
    static void CopySectors(uint8_t* to,const uint8_t* from,uint32_t count) {
        // The mount's backing pages and caller buffers are disjoint.
        uint32_t words=count*(FileStore::SectorSize/sizeof(uint32_t));
        asm volatile("cld; rep movsl" : "+D"(to), "+S"(from), "+c"(words) : : "memory", "cc");
    }
public:
    explicit BlockHeaderCache(BlockDevice& source,uint32_t blockSectors=FileStore::SectorsPerBlock,
                              uint32_t first=0):device(source),sectorsPerBlock(blockSectors),firstSector(first) { Clear(); }
    void UseAssetHeaders(AssetHeaders& headers) {
        assets=&headers;
        Clear();
    }
    // Storage is private to this mount and must outlive the cache.
    template<uint32_t Count,uint32_t Sectors>
    bool UseReadCache(ReadCache<Count,Sectors>& storage) {
        if (Sectors!=sectorsPerBlock) return false;
        tags=storage.tags;
        bytes=storage.bytes;
        slots=Count;
        for (auto& tag:storage.tags) tag.valid=0;
        return true;
    }
    bool Identify() override {
        Clear();
        return device.Identify();
    }
    uint32_t SectorCount() const override { return device.SectorCount(); }
    bool CanOverwriteSectors() const override { return device.CanOverwriteSectors(); }
    bool ReadSector(uint32_t sector,uint8_t* data) override {
        return ReadSectors(sector,1,data);
    }
    bool WriteSector(uint32_t sector,const uint8_t* data) override {
        return WriteSectors(sector,1,data);
    }
    bool WriteSectors(uint32_t first,uint32_t count,const uint8_t* data) override {
        if (!ValidTransfer(first,count,data)) return false;
        // A failed batch may already have written some of these sectors.
        for (uint32_t i=0;i<count;i++) {
            Entry* entry=Find(first+i);
            if (entry&&entry->sector==first+i) entry->sector=Empty;
            if (slots&&first+i>=firstSector) {
                const uint32_t block=(first+i-firstSector)/sectorsPerBlock;
                Tag& tag=tags[block%slots];
                if (tag.valid&&tag.block==block) tag.valid=0;
            }
        }
        return device.WriteSectors(first,count,data);
    }
    bool ReadSectors(uint32_t first,uint32_t count,uint8_t* data) override {
        if (!ValidTransfer(first,count,data)) return false;
        Entry* header=count==1?Find(first):nullptr;
        if (header&&header->sector==first) {
            gtos_lfs_memcpy(data,header->bytes,FileStore::SectorSize);
            return true;
        }
        // LittleFS reads within one block. Keep an exact sector mask for
        // partial reads. Never split a miss or speculate across a boundary.
        Tag* tag=nullptr;
        uint8_t* cached=nullptr;
        uint64_t mask=0;
        uint32_t block=0;
        if (slots&&first>=firstSector&&!(assets&&header)) {
            const uint32_t offset=(first-firstSector)%sectorsPerBlock;
            if (count<=sectorsPerBlock-offset) {
                block=(first-firstSector)/sectorsPerBlock;
                const uint32_t index=block%slots;
                tag=&tags[index];
                mask=(~uint64_t(0)>>(64-count))<<offset;
                cached=bytes+(index*sectorsPerBlock+offset)*FileStore::SectorSize;
                if ((tag->valid&mask)==mask&&tag->block==block) {
                    CopySectors(data,cached,count);
                    return true;
                }
            }
        }
        if (!device.ReadSectors(first,count,data)) return false;
        if (tag) {
            CopySectors(cached,data,count);
            if (!tag->valid||tag->block!=block) tag->valid=0;
            tag->block=block;
            tag->valid|=mask;
        }
        for (uint32_t i=0;i<count;i++) {
            Entry* entry=Find(first+i);
            if (entry) {
                gtos_lfs_memcpy(entry->bytes,data+(__UINTPTR_TYPE__)i*FileStore::SectorSize,FileStore::SectorSize);
                entry->sector=first+i;
            }
        }
        return true;
    }
    bool Flush() override { return device.Flush(); }
};
} }
#endif
