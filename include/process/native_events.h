#ifndef GTOS_PROCESS_NATIVE_EVENTS_H
#define GTOS_PROCESS_NATIVE_EVENTS_H
#include <process/native_event_endpoint.h>
namespace gtos { struct NativeEventFixture; namespace process {
struct NativeEventStatistics {
    uint32_t handles,objects,created,duplicated,closed,signals,reclaims,released;
    uint32_t peakHandles,peakObjects,limitHits;
};
// Bounded BSP event service. Never allocates user/physical pages or heap memory.
class NativeEvents:public NativeEventEndpoint {
    friend struct ::gtos::NativeEventFixture;
public:
    static const uint32_t MaximumHandles=64,MaximumObjects=32;
    static const uint32_t ContentMaximumHandles=2048,ContentMaximumObjects=1024;
    static const uint32_t BrowserMaximumHandles=8192,BrowserMaximumObjects=4096;
private:
    struct Object { uint32_t references;bool manual,signalled;uint16_t nextFree; };
    struct Handle { uint32_t id,owner,object,rights;uint16_t next; };
public:
    struct BrowserStorage {
    private:
        friend class NativeEvents;
        Object objects[BrowserMaximumObjects];
        Handle handles[BrowserMaximumHandles];
    };
private:
    Object localObjects[ContentMaximumObjects];
    Handle localHandles[ContentMaximumHandles];
    Object* objects;
    Handle* handles;
    // Entries are slot indices plus one, so zero marks the end of a chain.
    static const uint32_t HandleBuckets=ContentMaximumHandles;
    static_assert(!(HandleBuckets&(HandleBuckets-1))&&BrowserMaximumHandles<=0xffffU&&
                  BrowserMaximumObjects<=0xffffU&&ContentMaximumHandles<=BrowserMaximumHandles&&
                  ContentMaximumObjects<=BrowserMaximumObjects,
                  "Event handle index bounds");
    uint16_t handleHeads[HandleBuckets];
    uint16_t freeHandle,freeObject;
    uint32_t handleLimit;
    uint32_t nextId;
    NativeEventStatistics statistics;
    void (*notify)(void*,uint32_t);
    void* notifyContext;
    int Find(uint32_t owner,uint32_t id) const;
    void InitializeSlots(uint32_t handleCount,uint32_t objectCount);
    uint32_t PublishHandle(uint32_t owner,uint32_t object,uint32_t rights,int slot);
    int PlanCreate(uint32_t owner,uint32_t flags,uint32_t rights,int& handle,int& object);
    uint32_t PublishCreate(uint32_t owner,uint32_t flags,uint32_t rights,int handle,int object);
    void Drop(uint32_t index);
    void Notify(uint32_t bucket);
    NativeEvents(const NativeEvents&);
    NativeEvents& operator=(const NativeEvents&);
public:
    NativeEvents();
    // Only the full browser supplies external storage. It must outlive the endpoint.
    bool EnableContentProfile(BrowserStorage* storage=nullptr);
    virtual bool SetNotifier(void (*callback)(void*,uint32_t),void* context);
    virtual int32_t Call(uint32_t owner,memory::ProcessAddressSpace& space,
        uint32_t operation,uint32_t request,uint32_t bytes);
    virtual int32_t Select(uint32_t owner,const uint32_t* values,uint32_t count,
        uint32_t* pendingMask=nullptr);
    virtual void ReclaimOwner(uint32_t owner);
    // Trusted kernel admission only; not exposed as owner/PID syscall fields.
    int32_t CreateForOwner(uint32_t owner,uint32_t flags,uint32_t rights=GTOS_EVENT_RIGHT_ALL);
    int32_t DuplicateForOwner(uint32_t owner,uint32_t id,uint32_t recipient,uint32_t rights);
    int32_t Close(uint32_t owner,uint32_t id);
    int32_t Set(uint32_t owner,uint32_t id);
    int32_t Reset(uint32_t owner,uint32_t id);
    NativeEventStatistics Statistics() const;
};
} }
#endif
