#include <process/native_events.h>
#include <memory/criticalsection.h>
using namespace gtos;
using namespace gtos::memory;
using namespace gtos::process;
NativeEvents::NativeEvents():objects(localObjects),handles(localHandles),handleHeads{},nextId(1),
    statistics(),notify(0),notifyContext(0) {
    InitializeSlots(MaximumHandles,MaximumObjects);
}
void NativeEvents::InitializeSlots(uint32_t handleCount,uint32_t objectCount) {
    handleLimit=handleCount;
    freeHandle=freeObject=0;
    for (uint32_t i=handleCount;i;--i) {
        handles[i-1]={0,0,0,0,freeHandle};
        freeHandle=(uint16_t)i;
    }
    for (uint32_t i=objectCount;i;--i) {
        objects[i-1]={0,false,false,freeObject};
        freeObject=(uint16_t)i;
    }
}
bool NativeEvents::EnableContentProfile(BrowserStorage* storage) {
    InterruptGuard guard;
    if (notify||nextId!=1||handleLimit!=MaximumHandles) return false;
    if (storage) {
        handles=storage->handles;objects=storage->objects;
        InitializeSlots(BrowserMaximumHandles,BrowserMaximumObjects);
    } else InitializeSlots(ContentMaximumHandles,ContentMaximumObjects);
    return true;
}
bool NativeEvents::SetNotifier(void (*callback)(void*,uint32_t),void* context) {
    InterruptGuard guard;
    if (notify||!callback||!context) return false;
    notify=callback;notifyContext=context;return true;
}
void NativeEvents::Notify(uint32_t bucket) {if (notify) notify(notifyContext,bucket);}
int NativeEvents::Find(uint32_t owner,uint32_t id) const {
    if (!owner||!id) return -1;
    for (uint16_t slot=handleHeads[id&(HandleBuckets-1)];slot;slot=handles[slot-1].next) {
        const Handle& handle=handles[slot-1];
        if (handle.id==id&&handle.owner==owner) return slot-1;
    }
    return -1;
}
uint32_t NativeEvents::PublishHandle(uint32_t owner,uint32_t object,uint32_t rights,int slot) {
    const uint32_t id=nextId++;
    freeHandle=handles[slot].next;
    uint16_t& head=handleHeads[id&(HandleBuckets-1)];
    handles[slot]={id,owner,object,rights,head};
    head=(uint16_t)(slot+1);
    if (++statistics.handles>statistics.peakHandles) statistics.peakHandles=statistics.handles;
    return id;
}
int NativeEvents::PlanCreate(uint32_t owner,uint32_t flags,uint32_t rights,int& handle,int& object) {
    if (!owner||(flags&~3U)||!rights||(rights&~GTOS_EVENT_RIGHT_ALL)) return GTOS_EVENT_ERR_INVALID;
    if (!nextId||nextId>0x7fffffffU) return GTOS_EVENT_ERR_OVERFLOW;
    if (!freeHandle||!freeObject) {++statistics.limitHits;return GTOS_EVENT_ERR_LIMIT;}
    // Leave both lists untouched until the result has been copied to the caller.
    handle=freeHandle-1;object=freeObject-1;
    return 0;
}
uint32_t NativeEvents::PublishCreate(uint32_t owner,uint32_t flags,uint32_t rights,int handle,int object) {
    Object& value=objects[object];freeObject=value.nextFree;value.references=1;
    value.manual=(flags&GTOS_EVENT_MANUAL_RESET)!=0;value.signalled=(flags&GTOS_EVENT_INITIAL_SIGNAL)!=0;
    ++statistics.objects;++statistics.created;
    if (statistics.objects>statistics.peakObjects) statistics.peakObjects=statistics.objects;
    return PublishHandle(owner,(uint32_t)object,rights,handle);
}
int32_t NativeEvents::CreateForOwner(uint32_t owner,uint32_t flags,uint32_t rights) {
    InterruptGuard guard;int handle,object;int result=PlanCreate(owner,flags,rights,handle,object);
    return result?result:(int32_t)PublishCreate(owner,flags,rights,handle,object);
}
int32_t NativeEvents::DuplicateForOwner(uint32_t owner,uint32_t id,uint32_t recipient,uint32_t rights) {
    InterruptGuard guard;int index=Find(owner,id);
    if (index<0) return GTOS_EVENT_ERR_BAD_HANDLE;
    const Handle source=handles[index];
    if (!(source.rights&GTOS_EVENT_RIGHT_DUP)) return GTOS_EVENT_ERR_PERMISSION;
    if (!rights) rights=source.rights;
    if ((rights&~source.rights)||!recipient) return GTOS_EVENT_ERR_PERMISSION;
    if (!nextId||nextId>0x7fffffffU) return GTOS_EVENT_ERR_OVERFLOW;
    if (!freeHandle) {++statistics.limitHits;return GTOS_EVENT_ERR_LIMIT;}
    int target=freeHandle-1;
    ++objects[source.object].references;++statistics.duplicated;
    return (int32_t)PublishHandle(recipient,source.object,rights,target);
}
void NativeEvents::Drop(uint32_t index) {
    Handle& handle=handles[index];
    uint16_t* link=&handleHeads[handle.id&(HandleBuckets-1)];
    while (*link!=index+1) link=&handles[*link-1].next;
    *link=handle.next;
    Object& value=objects[handle.object];
    if (!--value.references) {
        value.manual=value.signalled=false;
        value.nextFree=freeObject;freeObject=(uint16_t)(handle.object+1);
        --statistics.objects;
    }
    handle={0,0,0,0,freeHandle};freeHandle=(uint16_t)(index+1);
    --statistics.handles;++statistics.closed;
}
int32_t NativeEvents::Close(uint32_t owner,uint32_t id) {
    InterruptGuard guard;int index=Find(owner,id);if (index<0) return GTOS_EVENT_ERR_BAD_HANDLE;
    const uint32_t bucket=handles[index].object%AllObjects;
    Drop((uint32_t)index);Notify(bucket);return 0;
}
int32_t NativeEvents::Set(uint32_t owner,uint32_t id) {
    InterruptGuard guard;int index=Find(owner,id);if (index<0) return GTOS_EVENT_ERR_BAD_HANDLE;
    if (!(handles[index].rights&GTOS_EVENT_RIGHT_SET)) return GTOS_EVENT_ERR_PERMISSION;
    const uint32_t object=handles[index].object;
    objects[object].signalled=true;++statistics.signals;Notify(object%AllObjects);return 0;
}
int32_t NativeEvents::Reset(uint32_t owner,uint32_t id) {
    InterruptGuard guard;int index=Find(owner,id);if (index<0) return GTOS_EVENT_ERR_BAD_HANDLE;
    if (!(handles[index].rights&GTOS_EVENT_RIGHT_RESET)) return GTOS_EVENT_ERR_PERMISSION;
    objects[handles[index].object].signalled=false;return 0;
}
int32_t NativeEvents::Select(uint32_t owner,const uint32_t* values,uint32_t count,uint32_t* pendingMask) {
    InterruptGuard guard;
    if (pendingMask) *pendingMask=0;
    if (!values||!count||count>GTOS_EVENT_WAIT_LIMIT) return GTOS_EVENT_ERR_INVALID;
    int indices[GTOS_EVENT_WAIT_LIMIT];
    // Complete validation before any automatic event can lose its signal.
    for (uint32_t i=0;i<count;++i) {
        indices[i]=Find(owner,values[i]);if (indices[i]<0) return GTOS_EVENT_ERR_BAD_HANDLE;
        if (!(handles[indices[i]].rights&GTOS_EVENT_RIGHT_WAIT)) return GTOS_EVENT_ERR_PERMISSION;
    }
    for (uint32_t i=0;i<count;++i) {
        Object& value=objects[handles[indices[i]].object];
        if (!value.signalled) continue;
        if (!value.manual) value.signalled=false;
        return (int32_t)i;
    }
    if (pendingMask) {
        uint32_t mask=0;
        for (uint32_t i=0;i<count;++i) mask|=1U<<(handles[indices[i]].object%AllObjects);
        *pendingMask=mask;
    }
    return GTOS_EVENT_ERR_PENDING;
}
void NativeEvents::ReclaimOwner(uint32_t owner) {
    InterruptGuard guard;if (!owner) return;
    ++statistics.reclaims;
    for (uint32_t i=0;i<handleLimit;++i) if (handles[i].id&&handles[i].owner==owner) {Drop(i);++statistics.released;}
    Notify(AllObjects);
}
NativeEventStatistics NativeEvents::Statistics() const {InterruptGuard guard;return statistics;}
int32_t NativeEvents::Call(uint32_t owner,ProcessAddressSpace& space,uint32_t operation,uint32_t address,uint32_t bytes) {
    InterruptGuard guard;
    if (operation==GTOS_SYS_EVENT_CREATE) {
        if (bytes!=sizeof(GtosEventCreateRequest)) return GTOS_EVENT_ERR_INVALID;
        GtosEventCreateRequest request;
        if (!space.CopyFromUser(&request,address,sizeof(request))) return GTOS_EVENT_ERR_BAD_ADDRESS;
        if (request.version!=GTOS_EVENT_ABI_VERSION) return GTOS_EVENT_ERR_UNAVAILABLE;
        if (!space.ValidateUserRange(request.result_va,sizeof(uint32_t),true)) return GTOS_EVENT_ERR_BAD_ADDRESS;
        int handle,object;int result=PlanCreate(owner,request.flags,GTOS_EVENT_RIGHT_ALL,handle,object);
        if (result) return result;
        // IF=0 on BSP: publication cannot fail after this fully checked copy.
        if (!space.CopyToUser(request.result_va,&nextId,sizeof(nextId))) return GTOS_EVENT_ERR_BAD_ADDRESS;
        PublishCreate(owner,request.flags,GTOS_EVENT_RIGHT_ALL,handle,object);return 0;
    }
    if (operation==GTOS_SYS_EVENT_DUP) {
        if (bytes!=sizeof(GtosEventDupRequest)) return GTOS_EVENT_ERR_INVALID;
        GtosEventDupRequest request;
        if (!space.CopyFromUser(&request,address,sizeof(request))) return GTOS_EVENT_ERR_BAD_ADDRESS;
        if (request.version!=GTOS_EVENT_ABI_VERSION) return GTOS_EVENT_ERR_UNAVAILABLE;
        return DuplicateForOwner(owner,request.handle,owner,request.rights);
    }
    if (operation!=GTOS_SYS_EVENT_CLOSE&&operation!=GTOS_SYS_EVENT_SET&&operation!=GTOS_SYS_EVENT_RESET)
        return GTOS_EVENT_ERR_UNAVAILABLE;
    if (bytes!=sizeof(GtosEventControlRequest)) return GTOS_EVENT_ERR_INVALID;
    GtosEventControlRequest request;
    if (!space.CopyFromUser(&request,address,sizeof(request))) return GTOS_EVENT_ERR_BAD_ADDRESS;
    if (request.version!=GTOS_EVENT_ABI_VERSION) return GTOS_EVENT_ERR_UNAVAILABLE;
    if (operation==GTOS_SYS_EVENT_CLOSE) return Close(owner,request.handle);
    return operation==GTOS_SYS_EVENT_SET?Set(owner,request.handle):Reset(owner,request.handle);
}
