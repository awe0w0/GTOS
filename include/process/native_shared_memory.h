#ifndef GTOS_PROCESS_NATIVE_SHARED_MEMORY_H
#define GTOS_PROCESS_NATIVE_SHARED_MEMORY_H

#include <process/native_shared_memory_endpoint.h>

namespace gtos { namespace process {

struct NativeSharedMemoryStatistics {
    uint32_t objects, handles, mappings;
    uint32_t peakObjects, peakHandles, peakMappings, limitHits;
};

class NativeSharedMemory : public NativeSharedMemoryEndpoint {
public:
    static const uint32_t MaximumObjects = 32, MaximumHandles = 64, MaximumMappings = 64;
    static const uint32_t ContentMaximumObjects = 256, ContentMaximumHandles = 512,
        ContentMaximumMappings = 512;
    static const uint32_t BrowserMaximumObjects = 1024, BrowserMaximumHandles = 2048,
        BrowserMaximumMappings = 2048;
    struct BrowserStorage;
    explicit NativeSharedMemory(memory::PhysicalMemoryManager& allocator);
    NativeSharedMemoryStatistics Statistics() const;
    // Only the full browser supplies external tables, for the life of the endpoint.
    bool EnableContentProfile(BrowserStorage* storage = nullptr);
    int32_t Call(uint32_t owner, memory::ProcessAddressSpace& space,
        uint32_t operation, uint32_t request, uint32_t bytes) override;
    void ReclaimOwner(uint32_t owner) override;
    // Trusted local transport only. Neither operation accepts a recipient PID
    // from userspace. A queued grant keeps the object alive under a kernel owner.
    int32_t DuplicateForOwner(uint32_t owner, uint32_t id, uint32_t recipient);
    int32_t MoveForOwner(uint32_t owner, uint32_t id, uint32_t recipient);
    int32_t CloseForOwner(uint32_t owner, uint32_t id);

private:
    struct Object {
        uint32_t firstFrame, bytes, mode, references;
    };
    struct Handle {
        uint32_t id, owner;
        Object* object;
    };
    struct Mapping {
        uint32_t owner, base, bytes, region;
        Object* object;
    };
public:
    struct BrowserStorage {
    private:
        friend class NativeSharedMemory;
        Object objects[BrowserMaximumObjects];
        Handle handles[BrowserMaximumHandles];
        Mapping mappings[BrowserMaximumMappings];
    };
private:
    memory::PhysicalMemoryManager& frames;
    Object localObjects[ContentMaximumObjects];
    Handle localHandles[ContentMaximumHandles];
    Mapping localMappings[ContentMaximumMappings];
    Object* objects;
    Handle* handles;
    Mapping* mappings;
    uint32_t nextHandle;
    uint32_t objectLimit, handleLimit, mappingLimit;
    NativeSharedMemoryStatistics statistics;

    NativeSharedMemory(const NativeSharedMemory&) = delete;
    NativeSharedMemory& operator=(const NativeSharedMemory&) = delete;
    Handle* FindHandle(uint32_t owner, uint32_t id);
    void DropReference(Object& object);
    int32_t Create(uint32_t owner, memory::ProcessAddressSpace& space,
        uint32_t bytes, uint32_t mode);
    int32_t Duplicate(uint32_t owner, Object& object);
    int32_t Map(uint32_t owner, memory::ProcessAddressSpace& space,
        uint32_t handle, uint32_t offset, uint32_t bytes, uint32_t writable, uint32_t result);
    int32_t Unmap(uint32_t owner, memory::ProcessAddressSpace& space,
        uint32_t base, uint32_t bytes);
};

} }
#endif
