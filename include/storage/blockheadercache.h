#ifndef GTOS_STORAGE_BLOCKHEADERCACHE_H
#define GTOS_STORAGE_BLOCKHEADERCACHE_H
#include <storage/filestore.h>
namespace gtos { namespace storage {
// Cache the first sector of aligned LittleFS blocks, where the CTZ links live.
// FileStore serializes access. The device must be exclusively owned by this
// volume, including writes. Writes and flushes still reach the device directly.
class BlockHeaderCache : public BlockDevice {
    enum { Entries = 128 };
    static const uint32_t Empty = 0xFFFFFFFFU;
    struct Entry {
        uint32_t sector;
        uint8_t bytes[FileStore::SectorSize];
    };
public:
    // Optional mount-owned storage for the browser's large, read-only volume.
    // Keep the regular cache small for profiles and other FileStore users.
    struct AssetHeaders { Entry slots[1024]; };
private:
    BlockDevice& device;
    const uint32_t sectorsPerBlock;
    const uint32_t firstSector;
    Entry entries[Entries];
    AssetHeaders* assets=nullptr;

    void Clear() {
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
public:
    explicit BlockHeaderCache(BlockDevice& source,uint32_t blockSectors=FileStore::SectorsPerBlock,
                              uint32_t first=0):device(source),sectorsPerBlock(blockSectors),firstSector(first) { Clear(); }
    void UseAssetHeaders(AssetHeaders& headers) {
        assets=&headers;
        Clear();
    }
    bool Identify() override {
        Clear();
        return device.Identify();
    }
    uint32_t SectorCount() const override { return device.SectorCount(); }
    bool CanOverwriteSectors() const override { return device.CanOverwriteSectors(); }
    bool ReadSector(uint32_t sector,uint8_t* data) override {
        if (!data) return false;
        Entry* entry=Find(sector);
        if (entry&&entry->sector==sector) {
            gtos_lfs_memcpy(data,entry->bytes,FileStore::SectorSize);
            return true;
        }
        if (!device.ReadSector(sector,data)) return false;
        if (entry) {
            gtos_lfs_memcpy(entry->bytes,data,FileStore::SectorSize);
            entry->sector=sector;
        }
        return true;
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
        }
        return device.WriteSectors(first,count,data);
    }
    bool ReadSectors(uint32_t first,uint32_t count,uint8_t* data) override {
        if (!ValidTransfer(first,count,data)) return false;
        if (count==1) return ReadSector(first,data);
        if (!device.ReadSectors(first,count,data)) return false;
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
