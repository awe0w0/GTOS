#include <process/native_runtime.h>
#include <storage/content_volume_layout.h>
#include <memorymanagement.h>
#include <process/resources.h>
#include <process/native_surface.h>
#include <process/native_windows.h>
#include <process/native_window_memory.h>
#include <process/vm_abi.h>
#include <process/readonly_abi.h>
#include <process/clock_abi.h>
#include <process/identity_abi.h>
#include <process/scheduling_abi.h>
#include <process/info_abi.h>
#include <process/file_abi.h>
#include <process/profile_space_abi.h>
#include <process/shared_memory_abi.h>
#include <process/system_memory_abi.h>
#include <process/elf32.h>
#include <process/fault_policy.h>
#include <memory/criticalsection.h>
#include <hardwarecommunication/native_entry_control.h>

#ifdef GTOS_NATIVE_RUNTIME_HOST_TEST
// The privileged boundary this unit replaces. Each answers a question a real machine answers; none of them decides what
// the runtime decides.
extern "C" uint32_t gtos_host_runtime_is_bsp();
extern "C" uint32_t gtos_host_runtime_cr3();
extern "C" uint32_t gtos_host_runtime_fast_entry();
extern "C" uint32_t gtos_host_runtime_flags();
extern "C" uint32_t gtos_host_runtime_cr0();
#endif
using namespace gtos;
using namespace gtos::memory;
using namespace gtos::process;
void printf(char*);
void printfHex32(uint32_t);
namespace {
    int VmError(ProcessMemoryError error) {
        switch (error) {
        case ProcessMemoryNoMemory: return GTOS_VM_ERR_NO_MEMORY;
        case ProcessMemoryLimit:
        case ProcessMemoryRegionLimit: return GTOS_VM_ERR_LIMIT;
        case ProcessMemoryHandleExhausted: return GTOS_VM_ERR_HANDLE_EXHAUSTED;
        case ProcessMemoryBadRange: return GTOS_VM_ERR_RANGE;
        case ProcessMemoryConflict: return GTOS_VM_ERR_CONFLICT;
        case ProcessMemoryPermission: return GTOS_VM_ERR_PERMISSION;
        default: return GTOS_VM_ERR_BAD_STATE;
        }
    }
#ifdef GTOS_NATIVE_RUNTIME_HOST_TEST
    // The host cannot execute the ID-bit probe, CPUID or an APIC-base MSR read; those are a protection fault. The seam
    // answers whether this is the bootstrap processor and nothing else.
    bool BootstrapApicFlag() { return gtos_host_runtime_is_bsp() != 0; }
    bool BootstrapProcessor() { return BootstrapApicFlag(); }
    uint32_t Cr3() { return gtos_host_runtime_cr3(); }
    bool DisableFastEntry() { return gtos_host_runtime_fast_entry() != 0; }
#else
    // Read the current CPU's architectural BSP bit. Only call after checking
    // CPUID for the local APIC and MSR support or after native activation.
    bool BootstrapApicFlag() {
        uint32_t low, high;
        asm volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(0x1B));
        return (low & 0x100) != 0;
    }
    bool BootstrapProcessor() {
        uint32_t before, after;
        asm volatile("pushfl; popl %0; movl %0,%1; xorl $0x200000,%1;"
                     "pushl %1; popfl; pushfl; popl %1; pushl %0; popfl"
                     : "=&r"(before), "=&r"(after) : : "cc", "memory");
        if (!((before ^ after) & 0x200000)) return false;
        uint32_t a, b, c, d;
        asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0));
        if (a < 1) return false;
        asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
        if ((d & 0x220) != 0x220) return false; // APIC and MSR required for identity.
        return BootstrapApicFlag();
    }
    bool DisableFastEntry() { return hardwarecommunication::DisableNativeFastEntry(); }
    uint32_t Cr3() { uint32_t value; asm volatile("mov %%cr3,%0" : "=r"(value)); return value; }
#endif
    void Zero(void* memory, uint32_t size) {
        uint8_t* bytes = (uint8_t*)memory;
        for (uint32_t i = 0; i < size; ++i) bytes[i] = 0;
    }
    uint32_t StackTop(uint32_t index) {
        return NativeRuntime::KernelStackArena + (index + 1) *
            (NativeRuntime::KernelStackPages + 1) * 4096;
    }
}
NativeRuntime* NativeRuntime::active = 0;
NativeRuntime::NativeRuntime() : slots(defaultSlots), slotCount(MaximumProcesses),
    paging(0), frames(0), scheduler(0), gdt(0),
    stacksPrepared(false), enabled(false), threadsEnabled(false), nextId(1), files(0), loopback(0),
    tcp(0), events(0), eventWaiters{}, sharedMemory(0), contentLaunch{}, contentFileImage{},
    stoppedContentChildren(0),
    clockPageFrame(0), clockPageUsers(0), applicationProcessor{} {
    Zero(&statistics, sizeof(statistics));
    for (uint32_t i = 0; i < MaximumProcesses; ++i) {
        Zero(&slots[i].status, sizeof(NativeStatus));
        NativeFpScrub(&slots[i].fp, sizeof(slots[i].fp));
        Zero(slots[i].stackFrames, sizeof(slots[i].stackFrames));
    }
}
bool NativeRuntime::AttachFiles(NativeFileEndpoint& endpoint) {
    InterruptGuard guard;
    if (enabled || files) return false;
    files = &endpoint;
    return true;
}
bool NativeRuntime::AttachLoopback(NativeLoopbackEndpoint& endpoint) {
    InterruptGuard guard;
    if (enabled || loopback) return false;
    loopback = &endpoint;
    return true;
}

bool NativeRuntime::AttachTcp(NativeTcpEndpoint& endpoint) {
    InterruptGuard guard;
    if (enabled || tcp) return false;
    tcp = &endpoint;
    return true;
}

bool NativeRuntime::AttachEvents(NativeEventEndpoint& endpoint) {
    InterruptGuard guard;
    if (enabled || events || !endpoint.SetNotifier(EventNotification, this)) return false;
    events = &endpoint;
    return true;
}
bool NativeRuntime::AttachSharedMemory(NativeSharedMemoryEndpoint& endpoint) {
    InterruptGuard guard;
    if (enabled || sharedMemory) return false;
    sharedMemory = &endpoint;
    return true;
}
bool NativeRuntime::PrepareStacks(KernelPaging& kernel, PhysicalMemoryManager& allocator,
                                  bool contentThreads, bool browserThreads) {
    InterruptGuard guard;
    PagingStatistics info = kernel.getStatistics();
    if (!BootstrapProcessor() || !kernel.usesAllocator(allocator) || stacksPrepared || enabled
        || !info.prepared || info.enabled || info.sealedForSharing)
        return false;
    // Include every leading/inter-slot/trailing guard in collision checks.
    PagingMapping mapping;
    if (browserThreads && !contentThreads) return false;
    static_assert(NativeBrowserThreadSlots + 64 <= TaskManager::MaxTaskCount,
                  "browser slots must leave scheduler headroom for kernel tasks");
    const uint32_t count = browserThreads ? NativeBrowserThreadSlots :
        contentThreads ? GTOS_CONTENT_THREAD_SLOT_LIMIT : MaximumProcesses;
    const uint32_t total = count * (KernelStackPages + 1) + 1;
    for (uint32_t i = 0; i < total; ++i)
        if (kernel.query(KernelStackArena + i * 4096, mapping)) return false;
    uint32_t storage = 0;
    const uint32_t storagePages = (count * sizeof(Slot) + 4095) / 4096;
    Slot* prepared = defaultSlots;
    if (contentThreads) {
        if (!allocator.allocateContiguous(storagePages, storage)) return false;
        Zero(reinterpret_cast<void*>(storage), storagePages * 4096);
        prepared = new (reinterpret_cast<void*>(storage)) Slot[count];
    }
    uint32_t mapped = 0;
    for (uint32_t i = 0; i < count; ++i) {
        for (uint32_t j = 0; j < KernelStackPages; ++j) {
            uint32_t& frame = prepared[i].stackFrames[j];
            const uint32_t address = StackTop(i) - (KernelStackPages - j) * 4096;
            if (!allocator.allocate(frame)) goto rollback;
            Zero((void*)frame, 4096);
            if (!kernel.mapOwnedPage(address, frame, true)) {
                allocator.free(frame); frame = 0; goto rollback;
            }
            ++mapped;
        }
    }
    slots = prepared; slotCount = count;
    paging = &kernel; frames = &allocator; stacksPrepared = true;
    return true;
rollback:
    for (uint32_t n = 0; n < mapped; ++n) {
        const uint32_t i = n / KernelStackPages, j = n % KernelStackPages;
        kernel.unmapOwnedPage(StackTop(i) - (KernelStackPages - j) * 4096);
        allocator.free(prepared[i].stackFrames[j]); prepared[i].stackFrames[j] = 0;
    }
    if (storage) {
        for (uint32_t i = 0; i < count; ++i) prepared[i].~Slot();
        allocator.freeContiguous(storage, storagePages);
    }
    // KernelPaging retains any newly created empty supervisor page table; it
    // still owns that frame and will reclaim it on pre-enable abandon().
    return false;
}
bool NativeRuntime::Activate(TaskManager& tasks, GlobalDescriptorTable& descriptors,
                             KernelPaging& kernel, PhysicalMemoryManager& allocator, NativeFpPolicy policy,
                             bool enableThreads) {
#ifdef GTOS_NATIVE_RUNTIME_HOST_TEST
    // A host process runs with interrupts enabled; the guest does not. The seam answers the flag register for the same
    // reason it answers CR3 and the bootstrap identity, and nothing else about Activate changes.
    const uint32_t flags = gtos_host_runtime_flags();
#else
    uint32_t flags; asm volatile("pushfl; popl %0" : "=r"(flags));
#endif
    PagingStatistics info = kernel.getStatistics();
    if (!BootstrapProcessor() || (flags & 0x200) || active || enabled || !stacksPrepared || paging != &kernel
        || frames != &allocator || !kernel.usesAllocator(allocator) || !info.enabled || !info.sealedForSharing
        || Cr3() != info.directoryAddress || tasks.CurrentTask()) return false;
    if (!DisableFastEntry()) return false;
    NativeFpRecord* records[NativeBrowserThreadSlots];
    for (uint32_t i = 0; i < slotCount; ++i) records[i] = &slots[i].fp;
    if (!fp.PrepareCpu(policy, kernel, records, slotCount)) return false;
    scheduler = &tasks; gdt = &descriptors;
    tasks.nativeGdt = gdt; tasks.kernelDirectory = info.directoryAddress;
    tasks.nativeFpEnabled = fp.Enabled();
#ifdef GTOS_NATIVE_RUNTIME_HOST_TEST
    // A host cannot read CR0. The value is recorded for the guest's own accounting and nothing decides on it here.
    tasks.kernelCr0 = gtos_host_runtime_cr0();
#else
    asm volatile("mov %%cr0,%0" : "=r"(tasks.kernelCr0));
#endif
    descriptors.LoadTaskState(StackTop(0));
    GtosClockReadResult clock = {};
    NativeRtcSnapshot calendar;
    if (scheduler->ReadClock(clock) == 0 && ReadNativeRtc(calendar))
        realtime.Initialize(calendar, clock);
    threadsEnabled = enableThreads; enabled = true; active = this;
    return true;
}
bool NativeRuntime::SafeKernelContext() const {
    return BootstrapProcessor() && enabled && scheduler && !scheduler->CurrentTask()
        && Cr3() == paging->getStatistics().directoryAddress;
}
NativeRuntime::Slot* NativeRuntime::FindLiveContentRoot(uint32_t id) {
    for (uint32_t i = 0; id && i < slotCount; ++i) {
        Slot& slot = slots[i];
        if (slot.occupied && slot.process == &slot && slot.content &&
            slot.status.id == id && slot.status.live) return &slot;
    }
    return 0;
}
NativeRuntime::Slot* NativeRuntime::FreeSlot(uint32_t& index) {
    for (index = 0; index < slotCount; ++index)
        if (!slots[index].occupied && !slots[index].space.Prepared()) return &slots[index];
    ++statistics.slotLimitHits;
    return 0;
}
void NativeRuntime::RecordAdmission() {
    // A stopped task still owns its slot, kernel stack and FP record until reap.
    const uint32_t occupied = ++statistics.created - statistics.reaped;
    if (occupied > statistics.peakSlots) statistics.peakSlots = occupied;
}
bool NativeRuntime::Admit(Slot& slot, uint32_t index, uint32_t entry, uint32_t& id,
                           uint32_t stackPages, const NativeEnvironment* environment,
                           uint32_t parent, NativeContentPolicy policy) {
    // Leave the upper half of the ID space to kernel-owned service handles.
    if (!nextId || nextId > 0x7fffffffU) return false;
    const uint32_t stackBottom = UserStackTop - stackPages * 4096;
    if (!slot.space.MapNewRange(stackBottom, stackPages * 4096, true)
        || !slot.space.Seal()) return false;
    const uint32_t top = StackTop(index);
    Zero((void*)(top - KernelStackPages * 4096), KernelStackPages * 4096);
    slot.task.Initialize(gdt->CodeSegmentSelector(), 0);
    slot.task.cpustate = (CPUState*)(top - sizeof(CPUState));
    Zero(slot.task.cpustate, sizeof(CPUState));
    CPUState& cpu = *slot.task.cpustate;
    cpu.cs = gdt->UserCodeSegmentSelector();
    cpu.ds = cpu.es = cpu.fs = cpu.gs = cpu.ss = gdt->UserDataSegmentSelector();
    cpu.eip = entry;
    cpu.esp = UserStackTop - 16; cpu.eflags = 0x202; // IF=1, IOPL=NT=VM=0.
    slot.task.userMode = true; slot.task.directoryAddress = slot.space.DirectoryAddress();
    slot.task.kernelStackTop = top;
    slot.task.nativeSlot = index;
    slot.task.nativeUserSlot = slotCount == NativeBrowserThreadSlots ? 0 : index;
    if (!fp.Initialize(slot.fp, nextId)) return false;
    if (environment) slot.environment = *environment;
    else slot.environment.Clear();
    slot.contentParent = parent;
    slot.contentPolicy = policy;
    if (!scheduler->AddTask(&slot.task)) {
        ++statistics.schedulerRefusals;
        fp.Invalidate(slot.fp); slot.environment.Clear(); return false;
    }
    Zero(&slot.status, sizeof(slot.status));
    id = slot.status.id = nextId++; slot.status.directory = slot.space.DirectoryAddress();
    slot.task.nativeId = id;
    slot.status.live = slot.occupied = true; RecordAdmission();
    slot.process = &slot; slot.stackHandle = 0; slot.content = false;
    slot.syscallRunTick = 0;
    slot.clockPageBase = 0;
    ClearEventWait(slot);
    slot.userStackBegin = stackBottom; slot.userStackEnd = UserStackTop;
    return true;
}
bool NativeRuntime::Create(const NativeImage& image, uint32_t& id) {
    InterruptGuard guard;
    id = 0;
    if (!SafeKernelContext() || !nextId || !image.code || !image.codeBytes || image.codeBytes > 4096
        || image.entryOffset >= image.codeBytes || image.dataBytes > 4096
        || (image.dataBytes && !image.data)) return false;
    uint32_t index; Slot* target = FreeSlot(index);
    if (!target || !target->space.Prepare(*paging, *frames)) return false;
    Slot& slot = *target;
    if (!slot.space.MapNewPage(CodeAddress, true)
        || !slot.space.MapNewPage(DataAddress, true)
        || !slot.space.CopyToUser(CodeAddress, image.code, image.codeBytes)
        || (image.dataBytes && !slot.space.CopyToUser(DataAddress, image.data, image.dataBytes))
        || !slot.space.ProtectPage(CodeAddress, false)
        || !Admit(slot, index, CodeAddress + image.entryOffset, id)) {
        slot.space.Destroy(); return false;
    }
    slot.codeCount = 1; slot.code[0].begin = CodeAddress;
    slot.code[0].end = CodeAddress + image.codeBytes;
    slot.dataCount = 1; slot.data[0].begin = DataAddress;
    slot.data[0].end = DataAddress + 4096;
    return true;
}
bool NativeRuntime::TrustedImage(const uint8_t* image, uint32_t bytes, uint32_t maximumBytes) const {
    const uint32_t address = (uint32_t)image;
    if (!address || !bytes || bytes > maximumBytes
        || (uint64_t)address + bytes > 0x100000000ULL) return false;
    const uint64_t end = (uint64_t)address + bytes;
    for (uint64_t page = address & ~4095U; page < end; page += 4096) {
        PagingMapping mapping;
        if (!paging->query((uint32_t)page, mapping) || mapping.userAccessible || mapping.cacheDisabled)
            return false;
    }
    return true;
}
bool NativeRuntime::CreateElf(const uint8_t* image, uint32_t bytes, uint32_t& id) {
    return CreateElf(image, bytes, id, Elf32MaximumPages);
}
bool NativeRuntime::CreateElf(const uint8_t* image, uint32_t bytes, uint32_t& id,
                              const NativeEnvironment& environment) {
    return CreateElfWithBudget(image, bytes, id, Elf32MaximumPages, 2, 0, &environment);
}
bool NativeRuntime::CreateElf(const uint8_t* image, uint32_t bytes, uint32_t& id,
                              uint32_t imagePageLimit) {
    return CreateElfWithBudget(image, bytes, id, imagePageLimit, 2,
        imagePageLimit > Elf32MaximumPages ? ProcessAddressSpace::MaximumPages : 0);
}
bool NativeRuntime::CreateElf(const uint8_t* image, uint32_t bytes, uint32_t& id,
                              const NativeElfLaunchProfile& profile) {
    id = 0;
    if (profile.stackPages < 2 || profile.stackPages > 128
        || !profile.runtimePages || profile.runtimePages > 1024) return false;
    return CreateElfWithBudget(image, bytes, id, profile.imagePageLimit,
        profile.stackPages, profile.runtimePages);
}
bool NativeRuntime::CreateElf(const uint8_t* image, uint32_t bytes, uint32_t& id,
                              const NativeElfLaunchProfile& profile, const NativeEnvironment& environment) {
    id = 0;
    if (profile.stackPages < 2 || profile.stackPages > 128
        || !profile.runtimePages || profile.runtimePages > 1024) return false;
    return CreateElfWithBudget(image, bytes, id, profile.imagePageLimit,
        profile.stackPages, profile.runtimePages, &environment);
}
bool NativeRuntime::CreateContentElf(const uint8_t* image, uint32_t bytes, uint32_t& id,
                                     const NativeElfLaunchProfile& profile, const NativeEnvironment& environment) {
    id = 0;
    if (profile.stackPages < 2 || profile.stackPages > 128 || !profile.runtimePages
        || profile.runtimePages > ProcessAddressSpace::MaximumContentCapacityPages) return false;
    return CreateElfWithBudget(image, bytes, id, profile.imagePageLimit,
        profile.stackPages, profile.runtimePages, &environment, ContentElf);
}
namespace {
    class ContentElfReader {
        Elf32ReadAt read;
        bool (*close)(void*);
        void* source;
    public:
        ContentElfReader(Elf32ReadAt operation, bool (*finish)(void*), void* context)
            : read(operation), close(finish), source(context) {}
        ~ContentElfReader() { Close(this); }
        static bool Read(void* context, uint32_t offset, void* buffer, uint32_t bytes) {
            auto& file = *static_cast<ContentElfReader*>(context);
            return file.read(file.source, offset, buffer, bytes);
        }
        static bool Close(void* context) {
            auto& file = *static_cast<ContentElfReader*>(context);
            auto finish = file.close;
            file.close = 0;
            return !finish || finish(file.source);
        }
    };
    bool SameImageLayout(const Elf32LoadPlan& first, const Elf32LoadPlan& second) {
        if (first.entry != second.entry || first.pageCount != second.pageCount ||
            first.segmentCount != second.segmentCount) return false;
        for (uint32_t i = 0; i < first.segmentCount; ++i) {
            const Elf32LoadSegment& a = first.segments[i];
            const Elf32LoadSegment& b = second.segments[i];
            if (a.flags != b.flags || a.virtualAddress != b.virtualAddress ||
                a.fileOffset != b.fileOffset || a.fileSize != b.fileSize ||
                a.memorySize != b.memorySize) return false;
        }
        return true;
    }
}
bool NativeRuntime::CreateContentElfFile(Elf32ReadAt read, bool (*close)(void*), void* source,
                                         uint32_t bytes, uint32_t& id,
                                         const NativeElfLaunchProfile& profile,
                                         const NativeEnvironment& environment,
                                         const void* immutableImage) {
    return LoadContentElfFile(read, close, source, bytes, id, profile, environment, immutableImage, 0,
                              NativeContentPolicy::Default);
}
bool NativeRuntime::LoadContentElfFile(Elf32ReadAt read, bool (*close)(void*), void* source,
                                      uint32_t bytes, uint32_t& id,
                                      const NativeElfLaunchProfile& profile,
                                      const NativeEnvironment& environment,
                                      const void* immutableImage, Slot* parent,
                                      NativeContentPolicy policy) {
    InterruptGuard guard;
    ContentElfReader reader(read, close, source);
    const uint32_t maximumCapacity = ProcessAddressSpace::MaximumContentFileCapacityPages;
    id = 0;
    if (!read || !close || !bytes || bytes > Elf32MaximumContentFilePages * Elf32PageSize
        || !SafeKernelContext() || !nextId || profile.stackPages < 2 || profile.stackPages > 128
        || !profile.runtimePages || profile.runtimePages > maximumCapacity ||
        profile.imagePageLimit > maximumCapacity - profile.runtimePages ||
        profile.stackPages > maximumCapacity - profile.runtimePages - profile.imagePageLimit)
        return false;
    if (!parent && immutableImage && contentFileImage.owner) return false;
    Elf32LoadPlan plan;
    Elf32Error validation;
    if (!ValidateContentElf32File(ContentElfReader::Read, &reader, bytes, plan, validation,
                                  profile.imagePageLimit)) return false;
    ProcessAddressSpace* imageSource = 0;
    if (parent && immutableImage && immutableImage == contentFileImage.identity &&
        parent->status.id == contentFileImage.owner) {
        if (bytes != contentFileImage.bytes || !SameImageLayout(plan, contentFileImage.plan))
            return false;
        imageSource = &parent->space;
    }
    if (!LoadElf(plan, 0, id, profile.stackPages, profile.runtimePages, &environment,
                 ContentElf, ContentElfReader::Read, &reader, ContentElfReader::Close, imageSource,
                 parent ? parent->status.id : 0, policy))
        return false;
    if (!parent && immutableImage) contentFileImage = {immutableImage, id, bytes, plan};
    return true;
}
bool NativeRuntime::CreateConnectedContentElfFile(uint32_t parent, Elf32ReadAt read,
    bool (*close)(void*), void* source, uint32_t bytes, NativeContentChild& result,
    const NativeElfLaunchProfile& profile, const NativeEnvironment& environment,
    const void* immutableImage, NativeContentPolicy policy) {
    InterruptGuard guard;
    ContentElfReader reader(read, close, source);
    result = {};
    if (!loopback || !read || !close || !SafeKernelContext() || !nextId) return false;
    Slot* parentSlot = FindLiveContentRoot(parent);
    if (!parentSlot) return false;

    char entry[] = GTOS_CONTENT_CHANNEL_ENV "=00000000";
    const GtosEnvironmentReadResult& input = environment.Snapshot();
    if (input.data_bytes > GTOS_ENVIRONMENT_DATA_BYTES - sizeof(entry)) return false;
    NativeLoopbackEndpoint::Pair pair;
    const uint32_t child = nextId;
    if (!loopback->CreatePair(parent, child, pair)) return false;

    const char digits[] = "0123456789abcdef";
    for (unsigned i = 0; i < 8; ++i)
        entry[sizeof(entry) - 9 + i] = digits[(pair.second >> (28 - 4 * i)) & 15];
    char data[GTOS_ENVIRONMENT_DATA_BYTES];
    for (unsigned i = 0; i < input.data_bytes; ++i) data[i] = input.data[i];
    for (unsigned i = 0; i < sizeof(entry); ++i) data[input.data_bytes + i] = entry[i];
    NativeEnvironment launch;
    if (launch.Assign(data, input.data_bytes + sizeof(entry)) &&
        LoadContentElfFile(ContentElfReader::Read, ContentElfReader::Close, &reader,
                           bytes, result.id, profile, launch, immutableImage, parentSlot, policy)) {
        result.channel = pair.first;
        return true;
    }
    loopback->CloseForOwner(parent, pair.first);
    loopback->CloseForOwner(child, pair.second);
    return false;
}

namespace {
    constexpr char ChildLaunchHeader[] =
        "GTOS_CONTENT_ASSET_DIR=" GTOS_CONTENT_ASSET_DIRECTORY "\0GTOS_CONTENT_ARG_COUNT=00";
    constexpr char ChildArgumentKey[] = "GTOS_CONTENT_ARG_00=";
    constexpr unsigned ChildChannelBytes = sizeof(GTOS_CONTENT_CHANNEL_ENV "=00000000");

    bool Matches(const char* argument, uint32_t bytes, const char* text, bool prefix = false) {
        uint32_t index = 0;
        while (text[index] && index < bytes && argument[index] == text[index]) ++index;
        return !text[index] && (prefix || index == bytes);
    }

    bool ValidChildArguments(const char* arguments, uint32_t length, uint32_t count,
                             NativeContentPolicy& policy) {
        uint32_t offset = 0;
        bool hasType = false;
        bool switches = true;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t first = offset;
            while (offset < length && arguments[offset]) ++offset;
            if (offset == length) return false;
            const char* argument = arguments + first;
            const uint32_t bytes = offset - first;
            if (switches && Matches(argument, bytes, "--")) switches = false;
            if (switches && (Matches(argument, bytes, "-type") ||
                Matches(argument, bytes, "-type=", true) || Matches(argument, bytes, "--type")))
                return false;
            if (switches && Matches(argument, bytes, "--type=", true)) {
                if (hasType || (!Matches(argument, bytes, "--type=renderer") &&
                    !Matches(argument, bytes, "--type=utility") &&
                    !Matches(argument, bytes, "--type=gpu-process"))) return false;
                hasType = true;
                if (Matches(argument, bytes, "--type=renderer"))
                    policy = NativeContentPolicy::Renderer;
            }
            ++offset;
        }
        return hasType && offset == length;
    }

    bool MakeChildEnvironment(const char* arguments, uint32_t count, NativeEnvironment& environment) {
        char data[GTOS_ENVIRONMENT_DATA_BYTES];
        uint32_t at = 0, arg = 0;
        for (char c : ChildLaunchHeader) data[at++] = c;
        data[at - 3] = static_cast<char>('0' + count / 10);
        data[at - 2] = static_cast<char>('0' + count % 10);
        for (uint32_t i = 1; i <= count; ++i) {
            for (unsigned j = 0; j + 1 < sizeof(ChildArgumentKey); ++j)
                data[at++] = ChildArgumentKey[j];
            data[at - 3] = static_cast<char>('0' + i / 10);
            data[at - 2] = static_cast<char>('0' + i % 10);
            do { data[at++] = arguments[arg]; } while (arguments[arg++]);
        }
        return environment.Assign(data, at);
    }

    // Renderers get their own address space, clocks, events and owned IPC.
    // Their only initial external capability is the browser's private stream.
    bool RendererSyscallAllowed(uint32_t operation) {
        switch (operation) {
        case GTOS_SYS_CONTENT_RENDERER_POLICY:
        case GTOS_SYS_ABI: case GTOS_SYS_ENVIRONMENT_READ: case GTOS_SYS_WRITE:
        case GTOS_SYS_YIELD: case GTOS_SYS_EXIT: case GTOS_SYS_TICKS:
        case GTOS_SYS_CLOCK_MAP: case GTOS_SYS_CLOCK_READ: case GTOS_SYS_REALTIME_READ:
        case GTOS_SYS_CPU_CLOCK_READ: case GTOS_SYS_SYSTEM_MEMORY_INFO:
        case GTOS_SYS_PROCESS_IDENTITY: case GTOS_SYS_PROCESS_AVAILABLE_CPUS: case GTOS_SYS_PROCESS_INFO:
        case GTOS_SYS_THREAD_SLOT_IDENTITY: case GTOS_SYS_THREAD_SLOT_INFO:
        case GTOS_SYS_THREAD_CREATE: case GTOS_SYS_THREAD_TRY_JOIN: case GTOS_SYS_THREAD_EXIT:
        case GTOS_SYS_THREAD_SLEEP_TICKS:
        case GTOS_SYS_VM_RESERVE: case GTOS_SYS_VM_SET_PERMISSIONS: case GTOS_SYS_VM_DECOMMIT:
        case GTOS_SYS_VM_DISCARD: case GTOS_SYS_VM_RELEASE: case GTOS_SYS_VM_TRIM:
        case GTOS_SYS_VM_QUERY: case GTOS_SYS_DATA_READONLY:
        case GTOS_SYS_EVENT_CREATE: case GTOS_SYS_EVENT_DUP: case GTOS_SYS_EVENT_CLOSE:
        case GTOS_SYS_EVENT_SET: case GTOS_SYS_EVENT_RESET: case GTOS_SYS_EVENT_WAIT:
        case GTOS_SYS_SHARED_MEMORY_CREATE: case GTOS_SYS_SHARED_MEMORY_DUP:
        case GTOS_SYS_SHARED_MEMORY_CLOSE: case GTOS_SYS_SHARED_MEMORY_CONVERT:
        case GTOS_SYS_SHARED_MEMORY_INFO: case GTOS_SYS_SHARED_MEMORY_MAP: case GTOS_SYS_SHARED_MEMORY_UNMAP:
        case GTOS_SYS_LOOPBACK_PAIR: case GTOS_SYS_LOOPBACK_READ: case GTOS_SYS_LOOPBACK_WRITE:
        case GTOS_SYS_LOOPBACK_INFO: case GTOS_SYS_LOOPBACK_SHUTDOWN_WRITE: case GTOS_SYS_LOOPBACK_CLOSE:
        case GTOS_SYS_LOOPBACK_READ_EVENT: case GTOS_SYS_LOOPBACK_WRITE_EVENT:
        case GTOS_SYS_LOOPBACK_SHARED_SEND: case GTOS_SYS_LOOPBACK_SHARED_TAKE:
        case GTOS_SYS_LOOPBACK_SHARED_WRITE_EVENT: case GTOS_SYS_LOOPBACK_STREAM_SEND:
        case GTOS_SYS_LOOPBACK_RECEIVE_GRANT:
        case GTOS_SYS_FILE_OPEN: case GTOS_SYS_FILE_STAT: case GTOS_SYS_FILE_READ:
        case GTOS_SYS_FILE_READ_AT: case GTOS_SYS_FILE_READ_BULK_AT: case GTOS_SYS_FILE_SEEK:
        case GTOS_SYS_FILE_SIZE: case GTOS_SYS_FILE_HANDLE_INFO: case GTOS_SYS_FILE_CLOSE:
        case GTOS_SYS_FILE_STREAM_MODE: case GTOS_SYS_FILE_DUP:
            return true;
        default:
            return false;
        }
    }
}

bool NativeRuntime::EnableContentChildLaunch(uint32_t parent, ContentBootstrap bootstrap, void* context) {
    InterruptGuard guard;
    if (!bootstrap || contentLaunch.bootstrap || !loopback || !SafeKernelContext() ||
        !FindLiveContentRoot(parent)) return false;
    contentLaunch.owner = parent;
    contentLaunch.bootstrap = bootstrap;
    contentLaunch.context = context;
    contentLaunch.nextTicket = 1;
    return true;
}

int32_t NativeRuntime::LaunchContentCall(Slot& slot, const CPUState& cpu) {
    if (!contentLaunch.bootstrap) return GTOS_CONTENT_LAUNCH_ERR_UNAVAILABLE;
    if (slot.status.id != contentLaunch.owner) return GTOS_CONTENT_LAUNCH_ERR_DENIED;
    if (cpu.eax == GTOS_SYS_CONTENT_LAUNCH) {
        GtosContentLaunchRequest request;
        if (cpu.ecx != sizeof(request)) return GTOS_CONTENT_LAUNCH_ERR_INVALID;
        if (!slot.space.CheckCopyLayout() ||
            !slot.space.CopyFromUserWithCheckedLayout(&request, cpu.ebx, sizeof(request)))
            return GTOS_CONTENT_LAUNCH_ERR_BAD_ADDRESS;
        if (request.version != GTOS_CONTENT_LAUNCH_ABI_VERSION || !request.count ||
            request.count > GTOS_CONTENT_LAUNCH_ARGUMENT_LIMIT || !request.arguments_bytes ||
            request.arguments_bytes > sizeof(contentLaunch.arguments) ||
            sizeof(ChildLaunchHeader) + request.count * (sizeof(ChildArgumentKey) - 1) +
                request.arguments_bytes + ChildChannelBytes > GTOS_ENVIRONMENT_DATA_BYTES)
            return GTOS_CONTENT_LAUNCH_ERR_INVALID;
        if (contentLaunch.ticket) return GTOS_CONTENT_LAUNCH_ERR_BUSY;
        if (contentLaunch.nextTicket > 0x7fffffffU) return GTOS_CONTENT_LAUNCH_ERR_LIMIT;
        if (!slot.space.CopyFromUserWithCheckedLayout(contentLaunch.arguments, request.arguments_va,
                request.arguments_bytes)) return GTOS_CONTENT_LAUNCH_ERR_BAD_ADDRESS;
        auto policy = NativeContentPolicy::Default;
        if (!ValidChildArguments(contentLaunch.arguments, request.arguments_bytes, request.count, policy))
            return GTOS_CONTENT_LAUNCH_ERR_INVALID;
        contentLaunch.policy = policy;
        contentLaunch.count = request.count;
        contentLaunch.complete = false;
        contentLaunch.ticket = contentLaunch.nextTicket++;
        return static_cast<int32_t>(contentLaunch.ticket);
    }
    GtosContentLaunchResultRequest request;
    if (cpu.ecx != sizeof(request)) return GTOS_CONTENT_LAUNCH_ERR_INVALID;
    if (!slot.space.CheckCopyLayout() ||
        !slot.space.CopyFromUserWithCheckedLayout(&request, cpu.ebx, sizeof(request)))
        return GTOS_CONTENT_LAUNCH_ERR_BAD_ADDRESS;
    if (request.version != GTOS_CONTENT_LAUNCH_ABI_VERSION ||
        request.result_bytes != sizeof(contentLaunch.result)) return GTOS_CONTENT_LAUNCH_ERR_INVALID;
    if (!request.ticket || request.ticket != contentLaunch.ticket) return GTOS_CONTENT_LAUNCH_ERR_NOT_FOUND;
    if (!contentLaunch.complete) return GTOS_CONTENT_LAUNCH_ERR_PENDING;
    if (!slot.space.CopyToUserWithCheckedLayout(request.result_va, &contentLaunch.result,
            sizeof(contentLaunch.result))) return GTOS_CONTENT_LAUNCH_ERR_BAD_ADDRESS;
    contentLaunch.ticket = 0;
    return 0;
}

void NativeRuntime::ServiceContentChildLaunch() {
    InterruptGuard guard;
    if (!contentLaunch.bootstrap || !contentLaunch.ticket || contentLaunch.complete ||
        !SafeKernelContext()) return;
    if (!FindLiveContentRoot(contentLaunch.owner)) { contentLaunch.ticket = 0; return; }
    ChildRecord* record = nullptr;
    for (auto& entry : contentLaunch.children) {
        if (!entry.id) { record = &entry; break; }
    }
    if (!record) {
        contentLaunch.result = {GTOS_CONTENT_LAUNCH_ERR_LIMIT, 0, 0};
        contentLaunch.complete = true;
        return;
    }
    NativeEnvironment environment;
    NativeContentChild child = {};
    const int32_t status = MakeChildEnvironment(contentLaunch.arguments, contentLaunch.count, environment)
        ? contentLaunch.bootstrap(contentLaunch.context, *this, contentLaunch.owner, environment,
                                  contentLaunch.policy, child)
        : GTOS_CONTENT_LAUNCH_ERR_INVALID;
    contentLaunch.result = {status, status ? 0 : child.id, status ? 0 : child.channel};
    contentLaunch.complete = true;
    if (!status) *record = {child.id, 1, {GTOS_CONTENT_LAUNCH_ABI_VERSION, GTOS_CONTENT_CHILD_RUNNING, 0, 0}};
}

NativeRuntime::ChildRecord* NativeRuntime::FindContentChild(uint32_t id) {
    for (auto& child : contentLaunch.children) if (id && child.id == id) return &child;
    return nullptr;
}

int32_t NativeRuntime::ContentChildCall(Slot& slot, const CPUState& cpu) {
    if (!contentLaunch.bootstrap) return GTOS_CONTENT_LAUNCH_ERR_UNAVAILABLE;
    if (slot.status.id != contentLaunch.owner) return GTOS_CONTENT_LAUNCH_ERR_DENIED;
    GtosContentChildRequest request;
    if (cpu.ecx != sizeof(request)) return GTOS_CONTENT_LAUNCH_ERR_INVALID;
    if (!slot.space.CheckCopyLayout() ||
        !slot.space.CopyFromUserWithCheckedLayout(&request, cpu.ebx, sizeof(request)))
        return GTOS_CONTENT_LAUNCH_ERR_BAD_ADDRESS;
    const bool status = cpu.eax == GTOS_SYS_CONTENT_CHILD_STATUS;
    const bool exit = cpu.eax == GTOS_SYS_CONTENT_CHILD_EXIT;
    if (request.version != GTOS_CONTENT_LAUNCH_ABI_VERSION ||
        request.result_bytes != (status ? sizeof(GtosContentChildStatus) : 0) ||
        (!status && !exit && request.value)) return GTOS_CONTENT_LAUNCH_ERR_INVALID;
    ChildRecord* record = FindContentChild(request.process_id);
    if (!record || !record->references) return GTOS_CONTENT_LAUNCH_ERR_NOT_FOUND;
    if (status) {
        return slot.space.CopyToUserWithCheckedLayout(request.value, &record->status, sizeof(record->status))
            ? 0 : GTOS_CONTENT_LAUNCH_ERR_BAD_ADDRESS;
    }
    if (exit) {
        if (!(record->status.flags & GTOS_CONTENT_CHILD_RUNNING)) return 0;
        for (uint32_t i = 0; i < slotCount; ++i) {
            Slot& child = slots[i];
            if (!child.occupied || child.status.id != record->id || child.contentParent != slot.status.id)
                continue;
            ++statistics.exited;
            StopGroup(child, request.value);
            return 0;
        }
        return GTOS_CONTENT_LAUNCH_ERR_NOT_FOUND;
    }
    if (cpu.eax == GTOS_SYS_CONTENT_CHILD_RETAIN) {
        if (record->references == 0xffffffffU) return GTOS_CONTENT_LAUNCH_ERR_LIMIT;
        ++record->references;
    } else if (!--record->references && (record->status.flags & GTOS_CONTENT_CHILD_REAPED)) {
        *record = {};
    }
    return 0;
}
bool NativeRuntime::CreateElfWithBudget(const uint8_t* image, uint32_t bytes, uint32_t& id,
                                        uint32_t imagePageLimit, uint32_t stackPages,
                                        uint32_t runtimePages, const NativeEnvironment* environment,
                                        ElfLaunchKind kind) {
    InterruptGuard guard;
    id = 0;
    const bool content = kind == ContentElf;
    const uint32_t maximumImagePages = content ? Elf32MaximumContentPages : Elf32MaximumLargePages;
    if (!imagePageLimit || imagePageLimit > maximumImagePages) return false;
    const bool large = imagePageLimit > Elf32MaximumPages;
    const uint32_t fileLimit = content || large ? maximumImagePages * 4096 : 2 * 1024 * 1024;
    if (!SafeKernelContext() || !nextId || !TrustedImage(image, bytes, fileLimit)) return false;
    Elf32LoadPlan plan;
    Elf32Error validation;
    const bool valid = content ? ValidateContentElf32(image, bytes, plan, validation, imagePageLimit)
                               : ValidateElf32(image, bytes, plan, validation, imagePageLimit);
    if (!valid) return false;
    return LoadElf(plan, image, id, stackPages, runtimePages, environment, kind);
}
bool NativeRuntime::LoadElf(const Elf32LoadPlan& plan, const uint8_t* image, uint32_t& id,
                            uint32_t stackPages, uint32_t runtimePages,
                            const NativeEnvironment* environment, ElfLaunchKind kind,
                            Elf32ReadAt read, void* source, bool (*close)(void*),
                            ProcessAddressSpace* imageSource, uint32_t parent, NativeContentPolicy policy) {
    const bool content = kind == ContentElf;
    const uint32_t capacity = runtimePages ? plan.pageCount + stackPages + runtimePages
                                          : ProcessAddressSpace::MaximumPages;
    const uint32_t maximumCapacity = read ? ProcessAddressSpace::MaximumContentFileCapacityPages :
        content ? ProcessAddressSpace::MaximumContentCapacityPages : ProcessAddressSpace::MaximumCapacityPages;
    if (capacity < ProcessAddressSpace::MaximumPages || capacity > maximumCapacity
        || plan.pageCount > capacity - stackPages)
        return false;
    const uint32_t stackBottom = UserStackTop - stackPages * 4096;
    const uint32_t reservedBegin = stackBottom - 4096, reservedEnd = UserStackTop + 4096;
    for (uint32_t i = 0; i < plan.segmentCount; ++i) {
        const Elf32LoadSegment& segment = plan.segments[i];
        const uint32_t begin = segment.virtualAddress & ~4095U;
        const uint32_t end = (segment.virtualAddress + segment.memorySize + 4095) & ~4095U;
        if (begin < reservedEnd && reservedBegin < end) return false;
    }
    uint32_t index; Slot* target = FreeSlot(index);
    if (!target) return false;
    const bool prepared = read ? target->space.PrepareContentFile(*paging, *frames, capacity, reservedBegin) :
        content ? target->space.PrepareContent(*paging, *frames, capacity, reservedBegin)
                : target->space.Prepare(*paging, *frames, capacity, reservedBegin);
    if (!prepared) {
        printf((char*)"NATIVE ELF ADDRESS SPACE FAILED ");
        printf((char*)ProcessAddressSpace::ErrorName(target->space.GetLastError()));
        printf((char*)"\n");
        return false;
    }
    Slot& slot = *target;
    uint32_t firstPage = 0;
    for (uint32_t i = 0; i < plan.segmentCount; ++i) {
        const Elf32LoadSegment& segment = plan.segments[i];
        const uint32_t begin = segment.virtualAddress & ~4095U;
        const uint32_t end = (segment.virtualAddress + segment.memorySize + 4095) & ~4095U;
        if (read) {
            if (imageSource && !(segment.flags & Elf32Write)) {
                if (!slot.space.BorrowFileImageSegment(*imageSource, firstPage, segment)) goto rollback;
            } else if (!slot.space.MapFileImageSegment(segment, read, source)) goto rollback;
            firstPage += (end - begin) / 4096;
            continue;
        }
        if (!slot.space.MapNewRange(begin, end - begin, true)) goto rollback;
        if (segment.fileSize &&
            !slot.space.CopyToUser(segment.virtualAddress, image + segment.fileOffset, segment.fileSize))
            goto rollback;
        if (!(segment.flags & Elf32Write) && !slot.space.ProtectRange(begin, end - begin, false))
            goto rollback;
    }
    if ((!close || close(source)) &&
        Admit(slot, index, plan.entry, id, stackPages, environment, parent, policy)) {
        slot.content = content;
        if (content && applicationProcessor.count)
            scheduler->SetAffinity(&slot.task, (1U << scheduler->OnlineProcessors()) - 1);
        slot.codeCount = slot.dataCount = 0;
        for (uint32_t i = 0; i < plan.segmentCount; ++i) {
            const Elf32LoadSegment& segment = plan.segments[i];
            if (segment.flags & Elf32Execute) {
                slot.code[slot.codeCount].begin = segment.virtualAddress;
                slot.code[slot.codeCount++].end = segment.virtualAddress + segment.memorySize;
            } else {
                slot.data[slot.dataCount].begin = segment.virtualAddress & ~4095U;
                slot.data[slot.dataCount++].end =
                    (segment.virtualAddress + segment.memorySize + 4095) & ~4095U;
            }
        }
        return true;
    }
rollback:
    printf((char*)"NATIVE ELF LOAD FAILED ");
    printf((char*)ProcessAddressSpace::ErrorName(slot.space.GetLastError()));
    printf((char*)"\n");
    slot.space.Destroy(); return false;
}
bool NativeRuntime::MemoryStatistics(uint32_t id, ProcessMemoryStatistics& result) const {
    InterruptGuard guard;
    if (!SafeKernelContext()) return false;
    for (uint32_t i = 0; i < slotCount; ++i)
        if (slots[i].occupied && slots[i].status.id == id && !slots[i].status.reaped)
            return slots[i].Space().QueryStatistics(result);
    return false;
}
NativeRuntime::Slot* NativeRuntime::Current(uint32_t* directory) {
    if (!enabled) return 0;
    Task* task = scheduler->CurrentTask();
    if (!task || !task->UserMode() || task->nativeSlot >= slotCount) return 0;
    Slot& slot = slots[task->nativeSlot];
    if (!slot.occupied || &slot.task != task) return 0;
    const uint32_t currentDirectory = Cr3();
    if (currentDirectory != slot.Space().DirectoryAddress()) return 0;
    if (directory) *directory = currentDirectory;
    return &slot;
}
void NativeRuntime::Observe(Slot& slot, const CPUState& cpu, uint32_t directory) {
    slot.status.observedCs = cpu.cs; slot.status.observedCr3 = directory;
    slot.status.observedEflags = cpu.eflags;
}
CPUState* NativeRuntime::Stop(Slot& slot, CPUState* cpu, uint32_t code) {
    StopGroup(*slot.process, code);
    return scheduler->Reschedule(cpu);
}
void NativeRuntime::StopGroup(Slot& process, uint32_t code) {
    const bool wasLive = process.status.live;
    const bool quiesced = QuiesceApplicationProcessor(process);
    for (uint32_t i = 0; i < applicationProcessor.count; ++i) {
        ApplicationProcessorLane& lane = applicationProcessor.lanes[i];
        if (lane.pending && lane.pending->process == &process) lane.pending = 0;
    }
    if (quiesced) {
        NativeSurfaceBank::Instance().ReclaimOwner(process.status.id);
        NativeWindows::Instance().ReclaimOwner(process.status.id);
    }
    for (uint32_t i = 0; i < slotCount; ++i) {
        Slot& member = slots[i];
        if (!member.occupied || member.process != &process || !member.status.live) continue;
        member.status.live = false; member.status.exitCode = code;
        ClearEventWait(member);
        scheduler->TerminateTask(&member.task);
    }
    if (wasLive && process.contentParent) {
        ++stoppedContentChildren;
        if (ChildRecord* record = FindContentChild(process.status.id)) {
            record->status.flags = 0;
            record->status.exit_code = code;
            record->status.fault_vector = process.status.faultVector;
        }
    }
}
bool NativeRuntime::QuiesceApplicationProcessor(Slot& process) {
    return !applicationProcessor.count || applicationProcessor.recall(*this, process);
}
int NativeRuntime::MapClockPage(Slot& process, uint32_t& base) {
    InterruptGuard guard;
    if (process.clockPageBase) {
        base = process.clockPageBase;
        return 0;
    }
    if (!QuiesceApplicationProcessor(process)) return GTOS_CLOCK_ERR_BAD_STATE;

    uint32_t frame = clockPageFrame;
    if (!frame) {
        if (!frames->allocateContiguous(1, frame)) return GTOS_VM_ERR_NO_MEMORY;
        if (!process.space.KernelAlias(frame, GTOS_CLOCK_PAGE_BYTES, true)) {
            frames->freeContiguous(frame, 1);
            return GTOS_CLOCK_ERR_BAD_STATE;
        }
        Zero(reinterpret_cast<void*>(frame), GTOS_CLOCK_PAGE_BYTES);
    }

    uint32_t region;
    if (!process.space.MapSharedFrames(frame, GTOS_CLOCK_PAGE_BYTES, false, base, region)) {
        if (!clockPageFrame) frames->freeContiguous(frame, 1);
        return VmError(process.space.GetLastError());
    }
    if (!clockPageFrame) {
        auto* page = reinterpret_cast<GtosClockPage*>(frame);
        page->version = GTOS_CLOCK_PAGE_ABI_VERSION;
        page->resolution_us = GTOS_CLOCK_RESOLUTION_US;
        scheduler->SetClockPage(page);
        clockPageFrame = frame;
    }
    process.clockPageBase = base;
    ++clockPageUsers;
    return 0;
}
bool NativeRuntime::StackPinned(const Slot& process, uint32_t handle) const {
    if (!handle) return false;
    for (uint32_t i = 0; i < slotCount; ++i)
        if (slots[i].occupied && slots[i].process == &process && slots[i].stackHandle == handle)
            return true;
    return false;
}
bool NativeRuntime::ExecutableEntry(const Slot& process, uint32_t entry) const {
    for (uint32_t i = 0; i < process.codeCount; ++i)
        if (entry >= process.code[i].begin && entry < process.code[i].end) return true;
    return false;
}
bool NativeRuntime::LoadedDataRange(const Slot& process, uint32_t address, uint32_t bytes) const {
    if (bytes / 4096 > ProcessAddressSpace::MaximumPages) return false;
    const uint32_t end = address + bytes;
    for (uint32_t page = address; page < end; page += 4096) {
        bool found = false;
        for (uint32_t i = 0; i < process.dataCount; ++i)
            if (page >= process.data[i].begin && page + 4096 <= process.data[i].end) {
                found = true; break;
            }
        if (!found) return false;
    }
    return true;
}
int NativeRuntime::CreateThreadWithCheckedLayout(Slot& caller, const GtosThreadCreateRequest& request) {
    Slot& process = *caller.process;
    ProcessAddressSpace& space = process.space;
    if (request.version != GTOS_THREAD_ABI_VERSION) return GTOS_THREAD_ERR_UNSUPPORTED;
    if (request.flags) return GTOS_THREAD_ERR_BAD_SIZE;
    if (!space.CheckCopyRange(request.result_va, sizeof(uint32_t), true))
        return GTOS_THREAD_ERR_BAD_ADDRESS;
    if (!ExecutableEntry(process, request.entry)
        || !space.CheckCopyRange(request.entry, 1, false)) return GTOS_THREAD_ERR_BAD_ADDRESS;
    ProcessMemoryRegionInfo region;
    if (!space.QueryRegion(request.stack_handle, region)) return GTOS_THREAD_ERR_BAD_STATE;
    if (region.bytes < 4 * 4096 || region.bytes > 64 * 4096
        || (region.base & 4095) || (region.bytes & 4095)) return GTOS_THREAD_ERR_BAD_STATE;
    const uint32_t begin = region.base + 4096, end = region.base + region.bytes - 4096;
    // QueryRegion has audited the whole layout. Check both guard pages and
    // the writable stack using that layout while the BSP holds interrupts off.
    if (space.CheckCopyRange(region.base, 4096, false)
        || space.CheckCopyRange(end, 4096, false)) return GTOS_THREAD_ERR_BAD_STATE;
    if (!space.CheckCopyRange(begin, end - begin, true)) return GTOS_THREAD_ERR_BAD_ADDRESS;
    if ((uint64_t)request.result_va < (uint64_t)region.base + region.bytes
        && (uint64_t)region.base < (uint64_t)request.result_va + sizeof(uint32_t))
        return GTOS_THREAD_ERR_BAD_ADDRESS;
    if (StackPinned(process, request.stack_handle)) return GTOS_THREAD_ERR_BUSY;
    uint32_t index; Slot* target = FreeSlot(index);
    if (!target || !nextId || nextId > 0x7FFFFFFFU) return GTOS_THREAD_ERR_LIMIT;
    uint32_t userSlot = index;
    if (slotCount == NativeBrowserThreadSlots) {
        // A stopped, unjoined thread still owns its user slot.
        static_assert(GTOS_CONTENT_THREAD_SLOT_LIMIT == 64, "the ABI slot set fits one mask");
        uint64_t used = 0;
        for (uint32_t i = 0; i < slotCount; ++i)
            if (slots[i].occupied && slots[i].process == &process)
                used |= 1ULL << slots[i].task.nativeUserSlot;
        const uint64_t available = ~used;
        if (!available) {
            ++statistics.processThreadLimitHits;
            return GTOS_THREAD_ERR_LIMIT;
        }
        const uint32_t low = static_cast<uint32_t>(available);
        userSlot = low ? __builtin_ctz(low) : 32U + __builtin_ctz(static_cast<uint32_t>(available >> 32));
    }
    const uint32_t esp = end - 20;
    uint32_t previous[2], initial[2] = {0, request.argument};
    if (!space.CopyFromUserWithCheckedLayout(previous, esp, sizeof(previous)))
        return GTOS_THREAD_ERR_BAD_ADDRESS;
    const uint32_t top = StackTop(index);
    Zero((void*)(top - KernelStackPages * 4096), KernelStackPages * 4096);
    target->task.Initialize(gdt->CodeSegmentSelector(), 0);
    target->task.cpustate = (CPUState*)(top - sizeof(CPUState));
    Zero(target->task.cpustate, sizeof(CPUState));
    CPUState& cpu = *target->task.cpustate;
    cpu.cs = gdt->UserCodeSegmentSelector();
    cpu.ds = cpu.es = cpu.fs = cpu.gs = cpu.ss = gdt->UserDataSegmentSelector();
    cpu.eip = request.entry; cpu.esp = esp; cpu.eflags = 0x202;
    target->task.userMode = true; target->task.directoryAddress = space.DirectoryAddress();
    target->task.kernelStackTop = top;
    target->task.nativeSlot = index;
    target->task.nativeUserSlot = userSlot;
    target->task.cpuProcess = &process.task;
    target->task.affinityMask = process.task.affinityMask;
    target->syscallRunTick = 0;
    if (!fp.Initialize(target->fp, nextId)) return GTOS_THREAD_ERR_BAD_STATE;
    if (!scheduler->AddTask(&target->task)) {
        ++statistics.schedulerRefusals;
        fp.Invalidate(target->fp); return GTOS_THREAD_ERR_LIMIT;
    }
    // IF=0 on BSP: the admitted task cannot run before all checked copies
    // finish. On failure restore stack bytes, remove its frame and FP owner.
    if (!space.CopyToUserWithCheckedLayout(esp, initial, sizeof(initial))
        || !space.CopyToUserWithCheckedLayout(request.result_va, &nextId, sizeof(nextId))) {
        space.CopyToUser(esp, previous, sizeof(previous));
        scheduler->RemoveTask(&target->task); fp.Invalidate(target->fp);
        return GTOS_THREAD_ERR_BAD_ADDRESS;
    }
    Zero(&target->status, sizeof(target->status));
    target->process = &process; target->stackHandle = request.stack_handle;
    ClearEventWait(*target);
    target->userStackBegin = begin; target->userStackEnd = end;
    target->status.id = nextId++; target->status.directory = space.DirectoryAddress();
    target->task.nativeId = target->status.id;
    target->status.live = target->occupied = true; RecordAdmission();
    return 0;
}
int NativeRuntime::TryJoin(Slot& caller, const GtosThreadJoinRequest& request) {
    if (request.version != GTOS_THREAD_ABI_VERSION) return GTOS_THREAD_ERR_UNSUPPORTED;
    ProcessAddressSpace& space = caller.Space();
    if (!space.ValidateUserRange(request.result_va, sizeof(uint32_t), true))
        return GTOS_THREAD_ERR_BAD_ADDRESS;
    if (request.thread_id == caller.status.id) return GTOS_THREAD_ERR_DEADLOCK;
    for (uint32_t i = 0; i < slotCount; ++i) {
        Slot& target = slots[i];
        if (!target.occupied || !request.thread_id || target.status.id != request.thread_id) continue;
        if (target.process != caller.process || target.process == &target)
            return GTOS_THREAD_ERR_NO_THREAD;
        if (target.status.live) return GTOS_THREAD_ERR_BUSY;
        if (target.task.State() != TaskTerminated) return GTOS_THREAD_ERR_BAD_STATE;
        target.status.statistics = target.task.Statistics();
        if (target.task.owner && !scheduler->RemoveTask(&target.task)) return GTOS_THREAD_ERR_BAD_STATE;
        if (target.fp.initialized) fp.Invalidate(target.fp);
        if (!space.CopyToUser(request.result_va, &target.status.exitCode, sizeof(uint32_t)))
            return GTOS_THREAD_ERR_BAD_ADDRESS;
        target.status.reaped = true; target.occupied = false; target.stackHandle = 0;
        ClearEventWait(target);
        target.process = &target; ++statistics.reaped;
        return 0;
    }
    return GTOS_THREAD_ERR_NO_THREAD;
}
void NativeRuntime::EventNotification(void* context, uint32_t bucket) {
    ((NativeRuntime*)context)->WakeEventWaiters(bucket);
}
void NativeRuntime::ClearEventWait(Slot& thread) {
    if (!thread.eventWaitCount) return;
    const uint32_t index = (uint32_t)(&thread - slots);
    eventWaiters.Remove(index, thread.eventWaitMask);
    --statistics.eventWaits;
    thread.eventWaitMask = 0;
    thread.eventWaitCount = 0; thread.eventWaitFrame = 0;
}
void NativeRuntime::WakeEventWaiters(uint32_t bucket) {
    InterruptGuard guard;
    if (!enabled || !scheduler || !events || !statistics.eventWaits) return;
    statistics.eventNotifyWaits += statistics.eventWaits;
    // Ascending slot order preserves selection when several waiters share an
    // auto-reset event. No slots without a registered wait are read.
    const uint32_t* candidates = eventWaiters.Candidates(bucket);
    for (uint32_t word = 0; word < (slotCount + 31) / 32; ++word) {
        for (uint32_t waiting = candidates[word]; waiting; waiting &= waiting - 1) {
            ++statistics.eventCandidates;
            Slot& thread = slots[word * 32 + __builtin_ctz(waiting)];
            // A timer may already have made this thread ready, or a kernel
            // manager may have put it to sleep for a different transaction.
            if (!thread.occupied || !thread.status.live || thread.task.State() != TaskSleeping
                || thread.task.statistics.sleeps != thread.eventWaitSleepCount) {
                ClearEventWait(thread);
                continue;
            }
            const int32_t result = events->Select(thread.process->status.id,
                thread.eventWaitHandles, thread.eventWaitCount);
            if (result == GTOS_EVENT_ERR_PENDING) continue;
            thread.eventWaitFrame->eax = (uint32_t)result;
            ClearEventWait(thread);
            scheduler->WakeTask(&thread.task);
        }
    }
}
CPUState* NativeRuntime::WaitForEvents(Slot& thread, CPUState* cpu) {
    InterruptGuard guard;
    if (!events) { cpu->eax = (uint32_t)GTOS_EVENT_ERR_UNAVAILABLE; return cpu; }
    if (cpu->ecx != sizeof(GtosEventWaitRequest)) {
        cpu->eax = (uint32_t)GTOS_EVENT_ERR_INVALID; return cpu;
    }
    GtosEventWaitRequest request;
    ProcessAddressSpace& space = thread.Space();
    // The BSP guard holds across both snapshots. Recheck each user range
    // against the same layout before either can affect an event's state.
    if (!space.CheckCopyLayout() ||
        !space.CopyFromUserWithCheckedLayout(&request, cpu->ebx, sizeof(request))) {
        cpu->eax = (uint32_t)GTOS_EVENT_ERR_BAD_ADDRESS; return cpu;
    }
    if (request.version != GTOS_EVENT_ABI_VERSION) {
        cpu->eax = (uint32_t)GTOS_EVENT_ERR_UNAVAILABLE; return cpu;
    }
    if (!request.count || request.count > GTOS_EVENT_WAIT_LIMIT
        || request.timeout_ticks > GTOS_EVENT_TIMEOUT_LIMIT) {
        cpu->eax = (uint32_t)GTOS_EVENT_ERR_INVALID; return cpu;
    }
    uint32_t handles[GTOS_EVENT_WAIT_LIMIT];
    if (!space.CopyFromUserWithCheckedLayout(handles, request.handles_va,
            request.count * sizeof(uint32_t))) {
        cpu->eax = (uint32_t)GTOS_EVENT_ERR_BAD_ADDRESS; return cpu;
    }
    uint32_t mask;
    int32_t result = events->Select(thread.process->status.id, handles, request.count, &mask);
    if (result != GTOS_EVENT_ERR_PENDING) { cpu->eax = (uint32_t)result; return cpu; }
    cpu->eax = (uint32_t)GTOS_EVENT_ERR_TIMEOUT;
    if (!request.timeout_ticks) return cpu;
    if (!scheduler->SleepTask(&thread.task, request.timeout_ticks)) {
        cpu->eax = (uint32_t)GTOS_EVENT_ERR_UNAVAILABLE; return cpu;
    }
    for (uint32_t i = 0; i < request.count; ++i) thread.eventWaitHandles[i] = handles[i];
    thread.eventWaitCount = request.count; thread.eventWaitFrame = cpu;
    thread.eventWaitSleepCount = thread.task.statistics.sleeps;
    const uint32_t index = (uint32_t)(&thread - slots);
    thread.eventWaitMask = mask;
    eventWaiters.Add(index, mask);
    ++statistics.eventWaits;
    // State check, sleep publication and rescheduling are one BSP IF0 action.
    // Timeout IRQs return the prewritten TIMEOUT; Set/Close replace it on wake.
    return scheduler->Reschedule(cpu);
}
CPUState* NativeRuntime::HandleSyscall(CPUState* cpu) {
    if (!cpu || (cpu->cs & 3) != 3) return 0;
    uint32_t directory;
    Slot* thread = Current(&directory);
    if (!thread) return 0;
    ClearEventWait(*thread);
    Slot* slot = thread->process;
    Observe(*thread, *cpu, directory); ++thread->status.systemCalls;
    if (applicationProcessor.count > 1) thread->syscallRunTick = thread->task.statistics.runTicks;
    cpu->eflags = (cpu->eflags & 0xCD5U) | 0x202U;
    const bool renderer = slot->contentPolicy == NativeContentPolicy::Renderer;
    if (renderer && !RendererSyscallAllowed(cpu->eax)) {
        cpu->eax = static_cast<uint32_t>(GTOS_CONTENT_LAUNCH_ERR_DENIED);
        return cpu;
    }
    switch (cpu->eax) {
    case GTOS_SYS_CONTENT_RENDERER_POLICY:
        cpu->eax = cpu->ebx || cpu->ecx ? static_cast<uint32_t>(GTOS_CONTENT_LAUNCH_ERR_INVALID)
            : renderer ? GTOS_CONTENT_RENDERER_POLICY_VERSION
                       : static_cast<uint32_t>(GTOS_CONTENT_LAUNCH_ERR_DENIED);
        break;
    case GTOS_SYS_ENVIRONMENT_READ: {
        if (cpu->ecx != GTOS_ENVIRONMENT_REQUEST_BYTES) {
            cpu->eax = (uint32_t)GTOS_ENVIRONMENT_ERR_BAD_SIZE; break;
        }
        GtosEnvironmentReadRequest request;
        if (!slot->space.CopyFromUser(&request, cpu->ebx, sizeof(request))) {
            cpu->eax = (uint32_t)GTOS_ENVIRONMENT_ERR_BAD_ADDRESS; break;
        }
        if (request.version != GTOS_ENVIRONMENT_ABI_VERSION) {
            cpu->eax = (uint32_t)GTOS_ENVIRONMENT_ERR_UNSUPPORTED; break;
        }
        if (request.flags || request.result_bytes != GTOS_ENVIRONMENT_RESULT_BYTES) {
            cpu->eax = (uint32_t)GTOS_ENVIRONMENT_ERR_BAD_SIZE; break;
        }
        if (!slot->space.ValidateUserRange(request.result_va, request.result_bytes, true)) {
            cpu->eax = (uint32_t)GTOS_ENVIRONMENT_ERR_BAD_ADDRESS; break;
        }
        cpu->eax = slot->space.CopyToUser(request.result_va, &slot->environment.Snapshot(),
            sizeof(GtosEnvironmentReadResult)) ? 0 : (uint32_t)GTOS_ENVIRONMENT_ERR_BAD_ADDRESS;
        break;
    }
    case GTOS_SYS_TCP_CONNECT:
    case GTOS_SYS_TCP_INFO:
    case GTOS_SYS_TCP_READ:
    case GTOS_SYS_TCP_WRITE:
    case GTOS_SYS_TCP_SHUTDOWN_WRITE:
    case GTOS_SYS_TCP_CLOSE:
        cpu->eax = tcp ? (uint32_t)tcp->Call(
            slot->status.id, slot->space, cpu->eax, cpu->ebx, cpu->ecx)
            : (uint32_t)GTOS_TCP_ERR_UNAVAILABLE;
        break;
    case GTOS_SYS_LOOPBACK_OPEN:
    case GTOS_SYS_LOOPBACK_BIND:
    case GTOS_SYS_LOOPBACK_LISTEN:
    case GTOS_SYS_LOOPBACK_CONNECT:
    case GTOS_SYS_LOOPBACK_ACCEPT:
    case GTOS_SYS_LOOPBACK_READ:
    case GTOS_SYS_LOOPBACK_WRITE:
    case GTOS_SYS_LOOPBACK_SHUTDOWN_WRITE:
    case GTOS_SYS_LOOPBACK_INFO:
    case GTOS_SYS_LOOPBACK_CLOSE:
    case GTOS_SYS_LOOPBACK_READ_EVENT:
    case GTOS_SYS_LOOPBACK_WRITE_EVENT:
    case GTOS_SYS_LOOPBACK_SHARED_SEND:
    case GTOS_SYS_LOOPBACK_SHARED_TAKE:
    case GTOS_SYS_LOOPBACK_SHARED_WRITE_EVENT:
    case GTOS_SYS_LOOPBACK_PAIR:
    case GTOS_SYS_LOOPBACK_STREAM_SEND:
    case GTOS_SYS_LOOPBACK_FILE_SEND:
    case GTOS_SYS_LOOPBACK_RECEIVE_GRANT:
        cpu->eax = loopback ? (uint32_t)loopback->Call(
            slot->status.id, slot->space, cpu->eax, cpu->ebx, cpu->ecx)
            : (uint32_t)GTOS_LOOPBACK_ERR_UNAVAILABLE;
        break;
    case GTOS_SYS_CONTENT_LAUNCH:
    case GTOS_SYS_CONTENT_LAUNCH_RESULT:
        cpu->eax = static_cast<uint32_t>(LaunchContentCall(*slot, *cpu));
        break;
    case GTOS_SYS_CONTENT_CHILD_STATUS:
    case GTOS_SYS_CONTENT_CHILD_EXIT:
    case GTOS_SYS_CONTENT_CHILD_RETAIN:
    case GTOS_SYS_CONTENT_CHILD_RELEASE:
        cpu->eax = static_cast<uint32_t>(ContentChildCall(*slot, *cpu));
        break;
    case GTOS_SYS_EVENT_CREATE:
    case GTOS_SYS_EVENT_DUP:
    case GTOS_SYS_EVENT_CLOSE:
    case GTOS_SYS_EVENT_SET:
    case GTOS_SYS_EVENT_RESET:
        cpu->eax = events ? (uint32_t)events->Call(slot->status.id, slot->space, cpu->eax, cpu->ebx, cpu->ecx)
            : (uint32_t)GTOS_EVENT_ERR_UNAVAILABLE;
        break;
    case GTOS_SYS_EVENT_WAIT: return WaitForEvents(*thread, cpu);
    case GTOS_SYS_SHARED_MEMORY_CREATE:
    case GTOS_SYS_SHARED_MEMORY_DUP:
    case GTOS_SYS_SHARED_MEMORY_CLOSE:
    case GTOS_SYS_SHARED_MEMORY_CONVERT:
    case GTOS_SYS_SHARED_MEMORY_INFO:
    case GTOS_SYS_SHARED_MEMORY_MAP:
    case GTOS_SYS_SHARED_MEMORY_UNMAP:
        if ((cpu->eax == GTOS_SYS_SHARED_MEMORY_MAP || cpu->eax == GTOS_SYS_SHARED_MEMORY_UNMAP)
            && !QuiesceApplicationProcessor(*slot)) {
            cpu->eax = (uint32_t)GTOS_SHARED_MEMORY_ERR_UNAVAILABLE; break;
        }
        cpu->eax = sharedMemory ? (uint32_t)sharedMemory->Call(
            slot->status.id, slot->space, cpu->eax, cpu->ebx, cpu->ecx)
            : (uint32_t)GTOS_SHARED_MEMORY_ERR_UNAVAILABLE;
        break;
    case GTOS_SYS_SYSTEM_MEMORY_INFO: {
        if (cpu->ecx != sizeof(GtosSystemMemoryRequest)) {
            cpu->eax = (uint32_t)GTOS_SYSTEM_MEMORY_ERR_SIZE; break;
        }
        GtosSystemMemoryRequest request;
        if (!slot->space.CopyFromUser(&request, cpu->ebx, sizeof(request))) {
            cpu->eax = (uint32_t)GTOS_SYSTEM_MEMORY_ERR_ADDRESS; break;
        }
        if (request.version != GTOS_SYSTEM_MEMORY_ABI_VERSION) {
            cpu->eax = (uint32_t)GTOS_SYSTEM_MEMORY_ERR_VERSION; break;
        }
        const auto stats = frames->getStatistics();
        const GtosSystemMemoryInfo result{GTOS_SYSTEM_MEMORY_ABI_VERSION, GTOS_VM_PAGE_BYTES,
            stats.usableFrames, stats.freeFrames};
        cpu->eax = slot->space.CopyToUser(request.result, &result, sizeof(result))
            ? 0 : (uint32_t)GTOS_SYSTEM_MEMORY_ERR_ADDRESS;
        break;
    }
    case GTOS_SYS_THREAD_SLOT_IDENTITY:
        cpu->ebx = thread->task.nativeUserSlot;
        cpu->edx = thread->status.id;
        cpu->eax = 0;
        break;
    case GTOS_SYS_THREAD_SLOT_INFO: {
        if (cpu->ecx != sizeof(GtosThreadSlotRequest)) {
            cpu->eax = (uint32_t)GTOS_THREAD_SLOT_ERR_SIZE; break;
        }
        GtosThreadSlotRequest request;
        if (!slot->space.CopyFromUser(&request, cpu->ebx, sizeof(request))) {
            cpu->eax = (uint32_t)GTOS_THREAD_SLOT_ERR_ADDRESS; break;
        }
        if (request.version != GTOS_THREAD_SLOT_ABI_VERSION) {
            cpu->eax = (uint32_t)GTOS_THREAD_SLOT_ERR_VERSION; break;
        }
        const GtosThreadSlotInfo result{GTOS_THREAD_SLOT_ABI_VERSION,
            thread->task.nativeUserSlot, thread->status.id};
        cpu->eax = slot->space.CopyToUser(request.result, &result, sizeof(result))
            ? 0 : (uint32_t)GTOS_THREAD_SLOT_ERR_ADDRESS;
        break;
    }
    case GTOS_SYS_FILE_OPEN:
    case GTOS_SYS_FILE_READ:
    case GTOS_SYS_FILE_WRITE:
    case GTOS_SYS_FILE_READ_AT:
    case GTOS_SYS_FILE_READ_BULK_AT:
    case GTOS_SYS_FILE_WRITE_AT:
    case GTOS_SYS_FILE_STREAM_MODE:
    case GTOS_SYS_FILE_SEEK:
    case GTOS_SYS_FILE_CLOSE:
    case GTOS_SYS_FILE_SYNC:
    case GTOS_SYS_FILE_TRUNCATE:
    case GTOS_SYS_FILE_STAT:
    case GTOS_SYS_FILE_MKDIR:
    case GTOS_SYS_FILE_REMOVE:
    case GTOS_SYS_FILE_REMOVE_TYPED:
    case GTOS_SYS_FILE_RENAME:
    case GTOS_SYS_FILE_DIR_OPEN:
    case GTOS_SYS_FILE_DIR_READ:
    case GTOS_SYS_FILE_DIR_REWIND:
    case GTOS_SYS_FILE_SIZE:
    case GTOS_SYS_FILE_HANDLE_INFO:
    case GTOS_SYS_FILE_DUP:
    case GTOS_SYS_FILE_TRY_LOCK:
    case GTOS_SYS_FILE_UNLOCK:
    case GTOS_SYS_PROFILE_SPACE:
        if (!files) cpu->eax = static_cast<uint32_t>(GTOS_FILE_ERR_UNAVAILABLE);
        else if (renderer) cpu->eax = static_cast<uint32_t>(
            files->CallContentAsset(slot->status.id, slot->space, cpu->eax, cpu->ebx, cpu->ecx));
        else cpu->eax = static_cast<uint32_t>(files->Call(slot->status.id, slot->space, cpu->eax, cpu->ebx, cpu->ecx));
        break;
    case GTOS_SYS_ABI: cpu->eax = GTOS_NATIVE_ABI_VERSION; break;
    case GTOS_SYS_TICKS: cpu->eax = scheduler->Ticks(); break;
    case GTOS_SYS_CPU_CLOCK_READ: {
        if (cpu->ecx != GTOS_CPU_CLOCK_REQUEST_BYTES) {
            cpu->eax = (uint32_t)GTOS_CPU_CLOCK_ERR_BAD_SIZE; break;
        }
        GtosCpuClockReadRequest request;
        if (!slot->space.CopyFromUser(&request, cpu->ebx, sizeof(request))) {
            cpu->eax = (uint32_t)GTOS_CPU_CLOCK_ERR_BAD_ADDRESS; break;
        }
        if (request.version != GTOS_CPU_CLOCK_ABI_VERSION) {
            cpu->eax = (uint32_t)GTOS_CPU_CLOCK_ERR_UNSUPPORTED; break;
        }
        if (request.flags || request.result_bytes != GTOS_CPU_CLOCK_RESULT_BYTES) {
            cpu->eax = (uint32_t)GTOS_CPU_CLOCK_ERR_BAD_SIZE; break;
        }
        if (request.scope != GTOS_CPU_CLOCK_THREAD && request.scope != GTOS_CPU_CLOCK_PROCESS) {
            cpu->eax = (uint32_t)GTOS_CPU_CLOCK_ERR_UNSUPPORTED; break;
        }
        if (!slot->space.ValidateUserRange(request.result_va, sizeof(GtosCpuClockReadResult), true)) {
            cpu->eax = (uint32_t)GTOS_CPU_CLOCK_ERR_BAD_ADDRESS; break;
        }
        GtosCpuClockReadResult result;
        const int status = scheduler->ReadCpuClock(request.scope, result);
        if (status < 0) cpu->eax = (uint32_t)status;
        else cpu->eax = slot->space.CopyToUser(request.result_va, &result, sizeof(result))
            ? 0 : (uint32_t)GTOS_CPU_CLOCK_ERR_BAD_ADDRESS;
        break;
    }
    case GTOS_SYS_CLOCK_MAP: {
        if (cpu->ebx != GTOS_CLOCK_PAGE_ABI_VERSION) {
            cpu->eax = (uint32_t)GTOS_CLOCK_ERR_UNSUPPORTED; break;
        }
        if (cpu->ecx) { cpu->eax = (uint32_t)GTOS_CLOCK_ERR_BAD_SIZE; break; }
        uint32_t base = 0;
        const int status = MapClockPage(*slot, base);
        if (!status) cpu->ebx = base;
        cpu->eax = (uint32_t)status;
        break;
    }
    case GTOS_SYS_CLOCK_READ: {
        if (cpu->ecx != GTOS_CLOCK_READ_REQUEST_BYTES) {
            cpu->eax = (uint32_t)GTOS_CLOCK_ERR_BAD_SIZE; break;
        }
        InterruptGuard guard;
        ProcessAddressSpace& space = slot->space;
        struct ClockExchange {
            GtosClockReadRequest request;
            GtosClockReadResult result;
        } exchange;
        // The request, its output and the kernel buffer share one checked
        // mapping layout for the duration of this BSP transaction.
        if (!space.CheckCopyLayout()
            || !space.CheckCopyRange(cpu->ebx, sizeof(exchange.request), false)
            || !space.Buffer((uint32_t)&exchange, sizeof(exchange), true)) {
            cpu->eax = (uint32_t)GTOS_CLOCK_ERR_BAD_ADDRESS; break;
        }
        space.ReadCheckedUserBytes(&exchange.request, cpu->ebx, sizeof(exchange.request));
        const GtosClockReadRequest& request = exchange.request;
        if (request.version != GTOS_CLOCK_ABI_VERSION) {
            cpu->eax = (uint32_t)GTOS_CLOCK_ERR_UNSUPPORTED; break;
        }
        if (request.flags || request.result_bytes != GTOS_CLOCK_READ_RESULT_BYTES) {
            cpu->eax = (uint32_t)GTOS_CLOCK_ERR_BAD_SIZE; break;
        }
        if (request.clock_id != GTOS_CLOCK_ID_MONOTONIC) {
            cpu->eax = (uint32_t)GTOS_CLOCK_ERR_UNSUPPORTED; break;
        }
        if (!space.CheckCopyRange(request.result_va, sizeof(exchange.result), true)) {
            cpu->eax = (uint32_t)GTOS_CLOCK_ERR_BAD_ADDRESS; break;
        }
        const int status = scheduler->ReadClock(exchange.result);
        if (status < 0) { cpu->eax = (uint32_t)status; break; }
        space.WriteCheckedUserBytes(request.result_va, &exchange.result, sizeof(exchange.result));
        cpu->eax = 0;
        break;
    }
    case GTOS_SYS_REALTIME_READ: {
        if (cpu->ecx != GTOS_REALTIME_READ_REQUEST_BYTES) {
            cpu->eax = (uint32_t)GTOS_REALTIME_ERR_BAD_SIZE; break;
        }
        GtosRealtimeReadRequest request;
        if (!slot->space.CopyFromUser(&request, cpu->ebx, sizeof(request))) {
            cpu->eax = (uint32_t)GTOS_REALTIME_ERR_BAD_ADDRESS; break;
        }
        if (request.version != GTOS_REALTIME_ABI_VERSION) {
            cpu->eax = (uint32_t)GTOS_REALTIME_ERR_UNSUPPORTED; break;
        }
        if (request.flags || request.result_bytes != GTOS_REALTIME_READ_RESULT_BYTES) {
            cpu->eax = (uint32_t)GTOS_REALTIME_ERR_BAD_SIZE; break;
        }
        if (!slot->space.ValidateUserRange(request.result_va, sizeof(GtosRealtimeReadResult), true)) {
            cpu->eax = (uint32_t)GTOS_REALTIME_ERR_BAD_ADDRESS; break;
        }
        GtosClockReadResult clock;
        GtosRealtimeReadResult result;
        const int clockStatus = scheduler->ReadClock(clock);
        const int status = clockStatus < 0 ? clockStatus : realtime.Read(clock, result);
        if (status < 0) cpu->eax = (uint32_t)status;
        else cpu->eax = slot->space.CopyToUser(request.result_va, &result, sizeof(result))
            ? 0 : (uint32_t)GTOS_REALTIME_ERR_BAD_ADDRESS;
        break;
    }
    case GTOS_SYS_PROCESS_IDENTITY:
        cpu->eax = 0;
        cpu->ebx = slot->status.id;
        cpu->edx = thread->status.id;
        break;
    case GTOS_SYS_PROCESS_AVAILABLE_CPUS: {
        if (cpu->ebx || cpu->ecx) {
            cpu->eax = static_cast<uint32_t>(GTOS_ERR_BAD_STATE); break;
        }
        static_assert(MaximumApplicationProcessors + 1 <= GTOS_PROCESS_AVAILABLE_CPUS_LIMIT,
            "CPU count must fit the scheduling ABI");
        uint32_t count = 1;
        if (slot->content) {
            const uint32_t affinity = slot->task.affinityMask;
            for (uint32_t i = 0; i < applicationProcessor.count; ++i)
                if ((affinity & (1U << (i + 1))) && !applicationProcessor.lanes[i].limited) ++count;
        }
        cpu->eax = count;
        break;
    }
    case GTOS_SYS_PROCESS_INFO: {
        if (cpu->ecx != GTOS_PROCESS_INFO_REQUEST_BYTES) {
            cpu->eax = (uint32_t)GTOS_PROCESS_INFO_ERR_BAD_SIZE; break;
        }
        InterruptGuard guard;
        struct ProcessInfoExchange {
            GtosProcessInfoRequest request;
            GtosProcessInfoResult result;
        } exchange;
        // Both copies use the same checked kernel buffer. The guard keeps
        // the buffer and the audited user layout fixed through the reply.
        if (!slot->space.CheckCopyLayout()
            || !slot->space.CheckCopyRange(cpu->ebx, sizeof(exchange.request), false)
            || !slot->space.Buffer((uint32_t)&exchange, sizeof(exchange), true)) {
            cpu->eax = (uint32_t)GTOS_PROCESS_INFO_ERR_BAD_ADDRESS; break;
        }
        slot->space.ReadCheckedUserBytes(&exchange.request, cpu->ebx, sizeof(exchange.request));
        const GtosProcessInfoRequest& request = exchange.request;
        if (request.version != GTOS_PROCESS_INFO_ABI_VERSION) {
            cpu->eax = (uint32_t)GTOS_PROCESS_INFO_ERR_UNSUPPORTED; break;
        }
        if (request.flags || request.result_bytes != GTOS_PROCESS_INFO_RESULT_BYTES) {
            cpu->eax = (uint32_t)GTOS_PROCESS_INFO_ERR_BAD_SIZE; break;
        }
        if (!slot->space.CheckCopyRange(request.result_va, sizeof(exchange.result), true)) {
            cpu->eax = (uint32_t)GTOS_PROCESS_INFO_ERR_BAD_ADDRESS; break;
        }
        const uint32_t processThreads = slotCount == NativeBrowserThreadSlots ?
            GTOS_CONTENT_THREAD_SLOT_LIMIT : slotCount;
        exchange.result = {GTOS_PROCESS_INFO_ABI_VERSION,
            slot->status.id, thread->status.id, thread->userStackBegin, thread->userStackEnd,
            ProcessAddressSpace::UserBase, ProcessAddressSpace::UserLimit,
            GTOS_VM_PAGE_BYTES, slot->space.CapacityPages(),
            slot->space.CapacityRegions(), threadsEnabled ? processThreads : 1, 1};
        slot->space.WriteCheckedUserBytes(request.result_va, &exchange.result, sizeof(exchange.result));
        cpu->eax = 0;
        break;
    }
    case GTOS_SYS_YIELD:
        cpu->eax = 0; ++thread->task.statistics.yields;
        return scheduler->Reschedule(cpu);
    case GTOS_SYS_THREAD_SLEEP_TICKS: {
        InterruptGuard guard;
        if (cpu->ecx != GTOS_THREAD_ABI_VERSION) {
            cpu->eax = (uint32_t)GTOS_THREAD_ERR_UNSUPPORTED;
            break;
        }
        if (!cpu->ebx || cpu->ebx > GTOS_THREAD_SLEEP_TICK_LIMIT) {
            cpu->eax = (uint32_t)GTOS_THREAD_ERR_BAD_SIZE;
            break;
        }
        if (!scheduler->SleepTask(&thread->task, cpu->ebx)) {
            cpu->eax = (uint32_t)GTOS_THREAD_ERR_BAD_STATE;
            break;
        }
        cpu->eax = 0;
        return scheduler->Reschedule(cpu);
    }
    case GTOS_SYS_EXIT:
        ++statistics.exited; return Stop(*thread, cpu, cpu->ebx);
    case GTOS_SYS_THREAD_EXIT:
        if (!threadsEnabled) { cpu->eax = (uint32_t)GTOS_THREAD_ERR_UNSUPPORTED; break; }
        if (thread == slot) { cpu->eax = (uint32_t)GTOS_THREAD_ERR_BAD_STATE; break; }
        thread->status.live = false; thread->status.exitCode = cpu->ebx;
        ++statistics.exited; scheduler->TerminateTask(&thread->task);
        return scheduler->Reschedule(cpu);
    case GTOS_SYS_THREAD_CREATE: {
        InterruptGuard guard;
        if (!threadsEnabled) { cpu->eax = (uint32_t)GTOS_THREAD_ERR_UNSUPPORTED; break; }
        if (cpu->ecx != GTOS_THREAD_CREATE_REQUEST_BYTES) {
            cpu->eax = (uint32_t)GTOS_THREAD_ERR_BAD_SIZE; break;
        }
        GtosThreadCreateRequest request;
        if (!slot->space.CheckCopyLayout() ||
            !slot->space.CopyFromUserWithCheckedLayout(&request, cpu->ebx, sizeof(request)))
            cpu->eax = (uint32_t)GTOS_THREAD_ERR_BAD_ADDRESS;
        else cpu->eax = (uint32_t)CreateThreadWithCheckedLayout(*thread, request);
        break;
    }
    case GTOS_SYS_THREAD_TRY_JOIN: {
        if (!threadsEnabled) { cpu->eax = (uint32_t)GTOS_THREAD_ERR_UNSUPPORTED; break; }
        if (cpu->ecx != GTOS_THREAD_JOIN_REQUEST_BYTES) {
            cpu->eax = (uint32_t)GTOS_THREAD_ERR_BAD_SIZE; break;
        }
        GtosThreadJoinRequest request;
        if (!slot->space.CopyFromUser(&request, cpu->ebx, sizeof(request)))
            cpu->eax = (uint32_t)GTOS_THREAD_ERR_BAD_ADDRESS;
        else cpu->eax = (uint32_t)TryJoin(*thread, request);
        break;
    }
    case GTOS_SYS_WRITE: {
        const uint32_t bytes = cpu->ecx;
        if (bytes > GTOS_NATIVE_WRITE_LIMIT) cpu->eax = (uint32_t)GTOS_ERR_TOO_LARGE;
        else if (!slot->space.CopyFromUser(bounce, cpu->ebx, bytes))
            cpu->eax = (uint32_t)GTOS_ERR_BAD_ADDRESS;
        else {
            // Validate/copy the WHOLE buffer before the first visible byte.
            // printf's string interface suppresses NUL bytes intentionally.
            char text[2] = {0, 0};
            for (uint32_t i = 0; i < bytes; ++i) { text[0] = bounce[i]; printf(text); }
            statistics.writtenBytes += bytes; cpu->eax = bytes;
        }
        thread->status.lastWriteResult = cpu->eax;
        break;
    }
    case GTOS_SYS_RESOURCE_INFO: {
        GtosResourceInfo info;
        const int result = ResourceInfo(cpu->ebx, info);
        if (result < 0) cpu->eax = (uint32_t)result;
        else if (!slot->space.CopyToUser(cpu->ecx, &info, sizeof(info)))
            cpu->eax = (uint32_t)GTOS_RESOURCE_ERR_BAD_ADDRESS;
        else cpu->eax = 0;
        break;
    }
    case GTOS_SYS_RESOURCE_READ: {
        // Check the wire size before reading any user request byte. Snapshot
        // once, so an output overlapping the request cannot alter this call.
        if (cpu->ecx != GTOS_RESOURCE_READ_REQUEST_BYTES) {
            cpu->eax = (uint32_t)GTOS_RESOURCE_ERR_BAD_SIZE;
            break;
        }
        GtosResourceReadRequest request;
        if (!slot->space.CopyFromUser(&request, cpu->ebx, sizeof(request))) {
            cpu->eax = (uint32_t)GTOS_RESOURCE_ERR_BAD_ADDRESS;
            break;
        }
        ResourceReadPlan plan;
        const int result = ResourcePlan(request, cpu->ecx, plan);
        if (result < 0) cpu->eax = (uint32_t)result;
        // Also copy a zero-byte plan: checked-copy retains the existing arena
        // requirement for empty output and validates the whole actual range.
        else if (!slot->space.CopyToUser(request.destination, plan.source, plan.bytes))
            cpu->eax = (uint32_t)GTOS_RESOURCE_ERR_BAD_ADDRESS;
        else cpu->eax = (uint32_t)result;
        break;
    }
    case GTOS_SYS_SURFACE_BEGIN: {
        if (cpu->ecx != GTOS_SURFACE_BEGIN_REQUEST_BYTES) {
            cpu->eax = (uint32_t)GTOS_SURFACE_ERR_BAD_SIZE;
            break;
        }
        GtosSurfaceBeginRequest request;
        if (!slot->space.CopyFromUser(&request, cpu->ebx, sizeof(request)))
            cpu->eax = (uint32_t)GTOS_SURFACE_ERR_BAD_ADDRESS;
        else cpu->eax = (uint32_t)NativeSurfaceBank::Instance().Begin(slot->status.id, request, cpu->ecx);
        break;
    }
    case GTOS_SYS_SURFACE_WRITE: {
        if (cpu->ecx != GTOS_SURFACE_WRITE_REQUEST_BYTES) {
            cpu->eax = (uint32_t)GTOS_SURFACE_ERR_BAD_SIZE;
            break;
        }
        GtosSurfaceWriteRequest request;
        if (!slot->space.CopyFromUser(&request, cpu->ebx, sizeof(request))) {
            cpu->eax = (uint32_t)GTOS_SURFACE_ERR_BAD_ADDRESS;
            break;
        }
        NativeSurfaceBank& surfaces = NativeSurfaceBank::Instance();
        const int result = surfaces.ValidateWrite(slot->status.id, request, cpu->ecx);
        static_assert(GTOS_SURFACE_WRITE_LIMIT <= GTOS_NATIVE_WRITE_LIMIT, "Surface bounce capacity");
        if (result < 0) cpu->eax = (uint32_t)result;
        else if (!slot->space.CopyFromUser(bounce, request.source, request.length))
            cpu->eax = (uint32_t)GTOS_SURFACE_ERR_BAD_ADDRESS;
        // Recheck owner/state and validate the WHOLE copied chunk before any
        // mutation. No user pointer survives this synchronous call.
        else cpu->eax = (uint32_t)surfaces.Write(slot->status.id, request, cpu->ecx, bounce);
        break;
    }
    case GTOS_SYS_SURFACE_PRESENT:
    case GTOS_SYS_SURFACE_ABORT: {
        const bool present = cpu->eax == GTOS_SYS_SURFACE_PRESENT;
        if (cpu->ecx != GTOS_SURFACE_CONTROL_REQUEST_BYTES) {
            cpu->eax = (uint32_t)GTOS_SURFACE_ERR_BAD_SIZE;
            break;
        }
        GtosSurfaceControlRequest request;
        if (!slot->space.CopyFromUser(&request, cpu->ebx, sizeof(request)))
            cpu->eax = (uint32_t)GTOS_SURFACE_ERR_BAD_ADDRESS;
        else if (present)
            cpu->eax = (uint32_t)NativeSurfaceBank::Instance().Present(slot->status.id, request, cpu->ecx);
        else cpu->eax = (uint32_t)NativeSurfaceBank::Instance().Abort(slot->status.id, request, cpu->ecx);
        break;
    }
    case GTOS_SYS_WINDOW_CREATE:
    case GTOS_SYS_WINDOW_CREATE_LARGE:
    case GTOS_SYS_WINDOW_SUBMIT:
    case GTOS_SYS_WINDOW_FRAME:
    case GTOS_SYS_WINDOW_FRAME_REGION:
    case GTOS_SYS_WINDOW_PRESENT:
    case GTOS_SYS_WINDOW_CLOSE:
    case GTOS_SYS_WINDOW_INFO:
    case GTOS_SYS_INPUT_READ: {
        // One syscall-shaped entry: the endpoint snapshots the request, applies
        // the version gate and does every copy through this adapter, which
        // forwards to the same production checked-copy used above.
        Slot& process = *slot->process;
        WindowAddressSpace memory(process.space);
        cpu->eax = (uint32_t)NativeWindows::Instance().Call(
            process.status.id, memory, cpu->eax, cpu->ebx, cpu->ecx, process.content);
        break;
    }
    case GTOS_SYS_VM_RESERVE: {
        if (cpu->ecx != GTOS_VM_RESERVE_REQUEST_BYTES) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_BAD_SIZE; break;
        }
        InterruptGuard guard;
        GtosVmReserveRequest request;
        if (!slot->space.CheckCopyLayout()
            || !slot->space.CopyFromUserWithCheckedLayout(&request, cpu->ebx, sizeof(request))) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_BAD_ADDRESS; break;
        }
        if (request.version != GTOS_VM_ABI_VERSION) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_UNSUPPORTED_VERSION; break;
        }
        if (!slot->space.CheckCopyRange(request.result, GTOS_VM_RESERVE_RESULT_BYTES, true)) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_BAD_ADDRESS; break;
        }
        uint32_t base = 0, handle = 0;
        if (!QuiesceApplicationProcessor(*slot)) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_BAD_STATE; break;
        }
        if (!slot->space.Reserve(request.length, request.alignment, request.hint, base, handle))
            cpu->eax = (uint32_t)VmError(slot->space.GetLastError());
        else {
            const GtosVmReserveResult result = {GTOS_VM_ABI_VERSION, handle, base,
                request.length, GTOS_VM_PAGE_BYTES};
            // Reserve audits the layout and changes only region metadata.
            if (slot->space.CopyToUserWithCheckedLayout(request.result, &result, sizeof(result))) cpu->eax = 0;
            else {
                slot->space.Release(handle);
                cpu->eax = (uint32_t)GTOS_VM_ERR_BAD_ADDRESS;
            }
        }
        break;
    }
    case GTOS_SYS_DATA_READONLY: {
        if (cpu->ecx != GTOS_READONLY_REQUEST_BYTES) {
            cpu->eax = (uint32_t)GTOS_READONLY_ERR_BAD_SIZE; break;
        }
        GtosDataReadonlyRequest request;
        if (!slot->space.CopyFromUser(&request, cpu->ebx, sizeof(request))) {
            cpu->eax = (uint32_t)GTOS_READONLY_ERR_BAD_ADDRESS; break;
        }
        if (request.version != GTOS_READONLY_ABI_VERSION) {
            cpu->eax = (uint32_t)GTOS_READONLY_ERR_UNSUPPORTED_VERSION; break;
        }
        if (!request.length || ((request.address | request.length) & 4095)
            || request.address < ProcessAddressSpace::UserBase
            || request.address >= ProcessAddressSpace::UserLimit
            || request.length > ProcessAddressSpace::UserLimit - request.address) {
            cpu->eax = (uint32_t)GTOS_READONLY_ERR_RANGE; break;
        }
        if (!LoadedDataRange(*slot, request.address, request.length)) {
            cpu->eax = (uint32_t)GTOS_READONLY_ERR_PERMISSION; break;
        }
        // The complete request is already snapshotted, even if it lies inside
        // the range being sealed. There is no user output buffer to write back.
        if (!QuiesceApplicationProcessor(*slot)) {
            cpu->eax = (uint32_t)GTOS_READONLY_ERR_BAD_STATE; break;
        }
        const bool ok = slot->space.SetDataReadOnly(request.address, request.length);
        cpu->eax = ok ? 0 : slot->space.GetLastError() == ProcessMemoryNotMapped
            ? (uint32_t)GTOS_READONLY_ERR_BAD_ADDRESS
            : (uint32_t)VmError(slot->space.GetLastError());
        break;
    }
    case GTOS_SYS_VM_SET_PERMISSIONS:
    case GTOS_SYS_VM_DECOMMIT:
    case GTOS_SYS_VM_DISCARD: {
        const uint32_t call = cpu->eax;
        if (cpu->ecx != GTOS_VM_RANGE_REQUEST_BYTES) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_BAD_SIZE; break;
        }
        GtosVmRangeRequest request;
        if (!slot->space.CopyFromUser(&request, cpu->ebx, sizeof(request))) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_BAD_ADDRESS; break;
        }
        if (request.version != GTOS_VM_ABI_VERSION) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_UNSUPPORTED_VERSION; break;
        }
        if (call != GTOS_SYS_VM_SET_PERMISSIONS && request.protection) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_BAD_STATE; break;
        }
        if (StackPinned(*slot, request.handle)) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_CONFLICT; break;
        }
        if (!QuiesceApplicationProcessor(*slot)) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_BAD_STATE; break;
        }
        const bool ok = call == GTOS_SYS_VM_SET_PERMISSIONS
            ? slot->space.SetPermissions(request.handle, request.offset, request.length, request.protection)
            : call == GTOS_SYS_VM_DECOMMIT
            ? slot->space.Decommit(request.handle, request.offset, request.length)
            : slot->space.Discard(request.handle, request.offset, request.length);
        cpu->eax = ok ? 0 : (uint32_t)VmError(slot->space.GetLastError());
        if (slot->content && call == GTOS_SYS_VM_SET_PERMISSIONS && request.protection &&
            (!ok || request.length > ProcessAddressSpace::MaximumPages * GTOS_VM_PAGE_BYTES)) {
            printf((char*)"CONTENT VM COMMIT BYTES "); printfHex32(request.length);
            printf((char*)" RESULT "); printfHex32(cpu->eax);
            printf((char*)" FREE "); printfHex32(frames->getStatistics().freeFrames);
            printf((char*)"\n");
            if (!ok && cpu->eax == (uint32_t)GTOS_VM_ERR_LIMIT) {
                printf((char*)"CONTENT VM LIMIT PID "); printfHex32(slot->status.id);
                printf((char*)" USED "); printfHex32(slot->space.pageCount);
                printf((char*)" CAPACITY "); printfHex32(slot->space.pageLimit);
                printf((char*)" HIGH FREE "); printfHex32(frames->getHighStatistics().freeFrames);
                printf((char*)"\n");
            }
        }
        break;
    }
    case GTOS_SYS_VM_RELEASE:
    case GTOS_SYS_VM_TRIM: {
        const bool release = cpu->eax == GTOS_SYS_VM_RELEASE;
        if (cpu->ecx != GTOS_VM_CONTROL_REQUEST_BYTES) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_BAD_SIZE; break;
        }
        GtosVmControlRequest request;
        if (!slot->space.CopyFromUser(&request, cpu->ebx, sizeof(request))) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_BAD_ADDRESS; break;
        }
        if (request.version != GTOS_VM_ABI_VERSION) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_UNSUPPORTED_VERSION; break;
        }
        if (release && request.length) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_BAD_STATE; break;
        }
        if (StackPinned(*slot, request.handle)) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_CONFLICT; break;
        }
        if (!QuiesceApplicationProcessor(*slot)) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_BAD_STATE; break;
        }
        const bool ok = release ? slot->space.Release(request.handle)
            : slot->space.Trim(request.handle, request.length);
        cpu->eax = ok ? 0 : (uint32_t)VmError(slot->space.GetLastError());
        break;
    }
    case GTOS_SYS_VM_QUERY: {
        if (cpu->ecx != GTOS_VM_QUERY_REQUEST_BYTES) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_BAD_SIZE; break;
        }
        InterruptGuard guard;
        GtosVmQueryRequest request;
        if (!slot->space.CheckCopyLayout()
            || !slot->space.CopyFromUserWithCheckedLayout(&request, cpu->ebx, sizeof(request))) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_BAD_ADDRESS; break;
        }
        if (request.version != GTOS_VM_ABI_VERSION) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_UNSUPPORTED_VERSION; break;
        }
        if (!slot->space.CheckCopyRange(request.result, GTOS_VM_REGION_INFO_BYTES, true)) {
            cpu->eax = (uint32_t)GTOS_VM_ERR_BAD_ADDRESS; break;
        }
        ProcessMemoryRegionInfo info;
        if (!slot->space.QueryRegion(request.handle, info))
            cpu->eax = (uint32_t)VmError(slot->space.GetLastError());
        else {
            const GtosVmRegionInfo result = {GTOS_VM_ABI_VERSION, request.handle,
                info.base, info.bytes, info.residentPages};
            // QueryRegion has just audited this same layout.
            cpu->eax = slot->space.CopyToUserWithCheckedLayout(request.result, &result, sizeof(result))
                ? 0 : (uint32_t)GTOS_VM_ERR_BAD_ADDRESS;
        }
        break;
    }
    default: cpu->eax = (uint32_t)GTOS_ERR_UNSUPPORTED; break;
    }
    return cpu;
}
CPUState* NativeRuntime::HandleFault(CPUState* cpu, uint32_t address) {
    if (!cpu || !RecoverableUserFault(*cpu)) return 0;
    uint32_t directory;
    Slot* slot = Current(&directory); if (!slot) return 0;
    Observe(*slot, *cpu, directory); slot->status.faultVector = cpu->vector;
    slot->status.faultError = cpu->error; slot->status.faultAddress = address;
    ++statistics.faulted;
    printf("\nNATIVE USER FAULT id="); printfHex32(slot->status.id);
    printf(" vector="); printfHex32(cpu->vector); printf("\n");
    if (slot->process->content) {
        printf("CONTENT SHELL FAULT TASK "); printfHex32(slot->status.id);
        printf(" PROCESS "); printfHex32(slot->process->status.id);
        printf(" PC "); printfHex32(cpu->eip); printf("\n");
        printf("CONTENT SHELL FAULT ADDRESS "); printfHex32(address);
        printf(" SP "); printfHex32(cpu->esp);
        printf(" STACK "); printfHex32(slot->userStackBegin);
        printf(" "); printfHex32(slot->userStackEnd);
        printf(" ERROR "); printfHex32(cpu->error); printf("\n");
    }
    return Stop(*slot, cpu, 0x80000000U | cpu->vector);
}
uint32_t NativeRuntime::Reap(bool childrenOnly) {
    InterruptGuard guard;
    if ((childrenOnly && !stoppedContentChildren) || !SafeKernelContext()) return 0;
    if (!childrenOnly) {
        if (contentLaunch.owner && !FindLiveContentRoot(contentLaunch.owner)) {
            contentLaunch.ticket = 0;
            contentLaunch.bootstrap = nullptr;
            contentLaunch.context = nullptr;
            contentLaunch.owner = 0;
            for (auto& child : contentLaunch.children) {
                child.references = 0;
                if (child.status.flags & GTOS_CONTENT_CHILD_REAPED) child = {};
            }
        }
        for (uint32_t i = 0; i < slotCount; ++i) {
            Slot& child = slots[i];
            if (child.occupied && child.process == &child && child.contentParent && child.status.live &&
                !FindLiveContentRoot(child.contentParent)) {
                ++statistics.exited;
                StopGroup(child, 0xF004);
            }
        }
    }
    // Shared executable frames stay with their owner until children's address
    // spaces are destroyed. Recall failures defer the owner as well.
    uint32_t reaped = stoppedContentChildren ? ReapStoppedProcesses(true) : 0;
    if (!childrenOnly) reaped += ReapStoppedProcesses(false);
    return reaped;
}
uint32_t NativeRuntime::ReapStoppedProcesses(bool children) {
    uint32_t reaped = 0;
    for (uint32_t i = 0; i < slotCount; ++i) {
        Slot& process = slots[i];
        if (!process.occupied || process.process != &process || process.status.live ||
            children != (process.contentParent != 0) || process.space.imageBorrowers) continue;
        if (!QuiesceApplicationProcessor(process)) continue;
        bool removed = true;
        for (uint32_t j = 0; j < slotCount; ++j) {
            Slot& member = slots[j];
            if (!member.occupied || member.process != &process) continue;
            if (member.status.live || member.task.State() != TaskTerminated) { removed = false; continue; }
            member.status.statistics = member.task.Statistics();
            if (member.task.owner && !scheduler->RemoveTask(&member.task)) { removed = false; continue; }
            // No task/frame may still reference the CR3 when Destroy runs.
            if (member.fp.initialized) fp.Invalidate(member.fp);
        }
        if (!removed) continue;
        NativeSurfaceBank::Instance().ReclaimOwner(process.status.id);
        NativeWindows::Instance().ReclaimOwner(process.status.id);
        if (files) files->ReclaimOwner(process.status.id);
        if (loopback) loopback->ReclaimOwner(process.status.id);
        if (tcp) tcp->ReclaimOwner(process.status.id);
        if (events) events->ReclaimOwner(process.status.id);
        if (!process.space.Destroy()) continue;
        if (process.status.id == contentFileImage.owner) contentFileImage = {};
        if (process.clockPageBase) {
            process.clockPageBase = 0;
            if (!--clockPageUsers) {
                scheduler->SetClockPage(0);
                frames->freeContiguous(clockPageFrame, 1);
                clockPageFrame = 0;
            }
        }
        if (sharedMemory) sharedMemory->ReclaimOwner(process.status.id);
        if (process.contentParent) {
            --stoppedContentChildren;
            if (ChildRecord* record = FindContentChild(process.status.id)) {
                record->status.flags = GTOS_CONTENT_CHILD_REAPED;
                if (!record->references) *record = {};
            }
            process.contentParent = 0;
        }
        for (uint32_t j = 0; j < slotCount; ++j) {
            Slot& member = slots[j];
            if (!member.occupied || member.process != &process) continue;
            member.occupied = false; member.status.reaped = true; member.stackHandle = 0;
            ClearEventWait(member);
            member.environment.Clear();
            member.process = &member; ++statistics.reaped; ++reaped;
        }
    }
    return reaped;
}
bool NativeRuntime::Status(uint32_t id, NativeStatus& result) const {
    InterruptGuard guard;
    for (uint32_t i = 0; i < slotCount; ++i) if (id && slots[i].status.id == id) {
        result = slots[i].status;
        if (slots[i].occupied) result.statistics = slots[i].task.Statistics();
        return true;
    }
    return false;
}
bool NativeRuntime::ReadMemory(uint32_t id, uint32_t address, void* out, uint32_t bytes) const {
    InterruptGuard guard;
    if (!SafeKernelContext()) return false;
    for (uint32_t i = 0; i < slotCount; ++i)
        if (slots[i].occupied && slots[i].status.id == id)
            return slots[i].Space().CopyFromUser(out, address, bytes);
    return false;
}
NativeStatistics NativeRuntime::Statistics() const { InterruptGuard guard; return statistics; }
NativeApplicationProcessorStatistics NativeRuntime::ApplicationProcessorStatistics() const {
    InterruptGuard guard;
    return applicationProcessor.statistics;
}
NativeRuntime* NativeRuntime::Active() { return active; }
bool NativeRuntime::ObserveSlot(uint32_t id, SlotObservation& result) const {
    InterruptGuard guard;
    for (uint32_t i = 0; i < slotCount; ++i) {
        if (!id || slots[i].status.id != id) continue;
        result.index = i;
        result.id = slots[i].status.id;
        result.directory = slots[i].status.directory;
        result.occupied = slots[i].occupied;
        result.live = slots[i].status.live;
        result.reaped = slots[i].status.reaped;
        return true;
    }
    return false;
}
uint32_t NativeRuntime::OccupiedSlots() const {
    InterruptGuard guard;
    uint32_t count = 0;
    for (uint32_t i = 0; i < slotCount; ++i) if (slots[i].occupied) ++count;
    return count;
}

bool NativeRuntime::RequestExit(uint32_t id, uint32_t code) {
    InterruptGuard guard;
    if (!SafeKernelContext()) return false;
    for (uint32_t i = 0; i < slotCount; ++i) {
        Slot& slot = slots[i];
        if (id && slot.occupied && slot.status.id == id && slot.status.live) {
            ++statistics.exited;
            StopGroup(*slot.process, code);
            return true;
        }
    }
    return false;
}

void NativeRuntime::EnterTrap(CPUState* cpu) {
    if (!fp.Enabled()) return;
    // Activate has already qualified APIC and MSR on the bootstrap CPU.
    // The AP worker IDTs do not dispatch into the native runtime.
    if (!enabled || !BootstrapApicFlag() || !cpu) fp.Panic("entry CPU/frame");
    const bool user = (cpu->cs & 3) == 3;
    Slot* slot = user ? Current() : 0;
    if (user) {
        if (!slot || !slot->status.live) fp.Panic("entry current slot");
        const uint32_t top = slot->task.kernelStackTop, address = (uint32_t)cpu;
        if (address < top - KernelStackPages * 4096 || address > top - sizeof(CPUState))
            fp.Panic("entry frame range");
    }
    fp.EnterKernel(slot ? &slot->fp : 0, slot ? slot->task.nativeSlot : slotCount,
                   slot ? slot->status.id : 0, user, cpu->vector);
}
NativeFpTransition* NativeRuntime::PrepareTrapReturn(CPUState* cpu) {
    if (!fp.Enabled()) return 0;
    if (!enabled || !BootstrapApicFlag() || !cpu) fp.Panic("return CPU/frame");
    const bool user = (cpu->cs & 3) == 3;
    Slot* slot = user ? Current() : 0;
    if (user) {
        if (!slot || !slot->status.live || slot->task.State() != TaskRunning)
            fp.Panic("return current slot");
        const uint32_t top = slot->task.kernelStackTop, address = (uint32_t)cpu;
        if (address < top - KernelStackPages * 4096 || address > top - sizeof(CPUState)
            || cpu->cs != gdt->UserCodeSegmentSelector() || cpu->ss != gdt->UserDataSegmentSelector())
            fp.Panic("return frame range/selectors");
    }
    if (!user && ((scheduler->CurrentTask() && scheduler->CurrentTask()->UserMode())
        || Cr3() != paging->getStatistics().directoryAddress))
        fp.Panic("kernel return task/CR3");
    return fp.PrepareReturn(slot ? &slot->fp : 0, slot ? slot->task.nativeSlot : slotCount,
                            slot ? slot->status.id : 0, user);
}
extern "C" void native_fp_enter_trap(CPUState* cpu) {
    NativeRuntime* runtime = NativeRuntime::Active();
    if (runtime) runtime->EnterTrap(cpu);
}
extern "C" NativeFpTransition* native_fp_prepare_return(CPUState* cpu) {
    NativeRuntime* runtime = NativeRuntime::Active();
    return runtime ? runtime->PrepareTrapReturn(cpu) : 0;
}

NativeFpStatistics NativeRuntime::FpStatistics() const {
    InterruptGuard guard; return fp.Statistics();
}
