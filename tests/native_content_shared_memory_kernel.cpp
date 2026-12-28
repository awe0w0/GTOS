#define NativeProcessSmoke ContentSharedMemoryUnusedBaseline
#include "native_process_smoke.cpp"
#undef NativeProcessSmoke
#include "../apps/native_content_build/gtos-platform/probe/memory_record.h"
#include <process/native_shared_memory.h>
#include <process/shared_memory_abi.h>

namespace {
    uint8_t image[65536];
    void FinishShared(bool pass) __attribute__((noreturn));
    void FinishShared(bool pass) {
        printf(pass ? (char*)"CONTENT SHARED MEMORY PASS\n" : (char*)"CONTENT SHARED MEMORY FAIL\n");
        asm volatile("outl %0,%1" : : "a"(pass ? 0x10U : 0x20U), "Nd"((uint16_t)0xf4));
        for (;;) asm volatile("cli; hlt");
    }
    void RequireShared(bool value, const char* reason) {
        if (value) return;
        printf((char*)"CONTENT SHARED MEMORY REJECT ");
        printf((char*)reason);
        printf((char*)"\n");
        FinishShared(false);
    }

    template <typename Request>
    int32_t CallShared(NativeSharedMemory& shared, ProcessAddressSpace& space,
                       uint32_t owner, uint32_t operation, const Request& request) {
        const uint32_t address = ProcessAddressSpace::UserBase;
        RequireShared(space.CopyToUser(address, &request, sizeof(request)), "capacity copy request");
        return shared.Call(owner, space, operation, address, sizeof(request));
    }

    NativeSharedMemory::BrowserStorage browserTables;

    void TestSharedCapacity(KernelPaging& paging, PhysicalMemoryManager& frames, bool content,
                            NativeSharedMemory::BrowserStorage* browser = nullptr) {
        const uint32_t baseline = frames.getStatistics().freeFrames;
        const uint32_t owner = 1;
        const uint32_t address = ProcessAddressSpace::UserBase;
        const uint32_t page = GTOS_SHARED_MEMORY_PAGE_BYTES;
        const uint32_t version = GTOS_SHARED_MEMORY_ABI_VERSION;
        const uint32_t kernelDirectory = paging.getStatistics().directoryAddress;
        const uint32_t objects = browser ? NativeSharedMemory::BrowserMaximumObjects
                               : content ? NativeSharedMemory::ContentMaximumObjects
                                         : NativeSharedMemory::MaximumObjects;
        const uint32_t handles = browser ? NativeSharedMemory::BrowserMaximumHandles
                               : content ? NativeSharedMemory::ContentMaximumHandles
                                         : NativeSharedMemory::MaximumHandles;
        const uint32_t mappings = browser ? NativeSharedMemory::BrowserMaximumMappings
                                : content ? NativeSharedMemory::ContentMaximumMappings
                                          : NativeSharedMemory::MaximumMappings;
        NativeSharedMemory shared(frames);
        if (content) RequireShared(shared.EnableContentProfile(browser), "enable Content shared profile");
        ProcessAddressSpace space, peer;
        // The browser table spans two independent sets of user regions.
        const uint32_t localMappings = browser ? mappings / 2 : mappings;
        uint32_t capacity = localMappings + 2;
        if (capacity < ProcessAddressSpace::MaximumPages)
            capacity = ProcessAddressSpace::MaximumPages;
        RequireShared(space.PrepareContent(paging, frames, capacity, ProcessAddressSpace::DynamicLimit),
                      "prepare capacity address space");
        RequireShared(space.MapNewPage(address, true), "map capacity request page");
        RequireShared(space.MapNewPage(address + page, true), "map adjacent result page");
        RequireShared(space.Seal(), "seal capacity address space");
        const GtosSharedMemoryCreateRequest create{version, page, GTOS_SHARED_MEMORY_UNSAFE};
        uint32_t objectHandles[NativeSharedMemory::BrowserMaximumObjects];
        for (uint32_t i = 0; i < objects; ++i) {
            const int32_t id = CallShared(shared, space, owner, GTOS_SYS_SHARED_MEMORY_CREATE, create);
            RequireShared(id > 0, "fill shared objects");
            objectHandles[i] = id;
        }
        RequireShared(CallShared(shared, space, owner, GTOS_SYS_SHARED_MEMORY_CREATE, create) ==
                          GTOS_SHARED_MEMORY_ERR_LIMIT,
                      "shared object cap");
        RequireShared(!shared.EnableContentProfile(), "refuse changing a live shared table");
        const GtosSharedMemoryControlRequest duplicate{version, objectHandles[0]};
        RequireShared(CallShared(shared, space, owner + 1, GTOS_SYS_SHARED_MEMORY_DUP, duplicate) ==
                          GTOS_SHARED_MEMORY_ERR_BAD_HANDLE,
                      "shared handle owner isolation");
        int32_t peerId = 0;
        if (browser) {
            RequireShared(peer.PrepareContent(paging, frames, capacity, ProcessAddressSpace::DynamicLimit) &&
                          peer.MapNewPage(address, true) && peer.Seal(), "prepare peer");
            peerId = shared.DuplicateForOwner(owner, objectHandles[0], owner + 1);
            RequireShared(peerId > 0, "grant peer handle");
        }
        for (uint32_t i = objects + (browser ? 1 : 0); i < handles; ++i)
            RequireShared(CallShared(shared, space, owner, GTOS_SYS_SHARED_MEMORY_DUP, duplicate) > 0,
                          "fill shared handles");
        RequireShared(CallShared(shared, space, owner, GTOS_SYS_SHARED_MEMORY_DUP, duplicate) ==
                          GTOS_SHARED_MEMORY_ERR_LIMIT,
                      "shared handle cap");

        const uint32_t directory = space.DirectoryAddress();
        asm volatile("movl %0, %%cr3" : : "r"(directory) : "memory");
        GtosSharedMemoryMapRequest map{version, objectHandles[0], 0, page, 0, address + 2 * page - 2};
        uint16_t marker = 0x9b37, intact = 0;
        RequireShared(space.CopyToUser(map.result, &marker, sizeof(marker)), "seed split result");
        RequireShared(CallShared(shared, space, owner, GTOS_SYS_SHARED_MEMORY_MAP, map) ==
                          GTOS_SHARED_MEMORY_ERR_BAD_ADDRESS,
                      "refuse result spanning an unmapped page");
        RequireShared(space.CopyFromUser(&intact, map.result, sizeof(intact)) && intact == marker,
                      "refusal preserves the accessible half of the result");
        map.result = address + page - 2;
        for (uint32_t i = 0; i < localMappings; ++i) {
            map.handle = objectHandles[i % objects];
            RequireShared(CallShared(shared, space, owner, GTOS_SYS_SHARED_MEMORY_MAP, map) == 0,
                          "fill shared mappings");
            if (!i) {
                uint32_t alias = 0;
                RequireShared(space.CopyFromUser(&alias, map.result, sizeof(alias)) &&
                                  alias >= ProcessAddressSpace::DynamicBase &&
                                  space.ValidateUserRange(alias, page, false),
                              "accept a result crossing two writable pages");
                map.result = address + 64;
            }
        }
        if (browser) {
            asm volatile("movl %0, %%cr3" : : "r"(peer.DirectoryAddress()) : "memory");
            map.handle = peerId;
            for (uint32_t i = localMappings; i < mappings; ++i)
                RequireShared(CallShared(shared, peer, owner + 1, GTOS_SYS_SHARED_MEMORY_MAP, map) == 0,
                              "fill browser mappings from peer");
            asm volatile("movl %0, %%cr3" : : "r"(directory) : "memory");
            map.handle = objectHandles[0];
        }
        RequireShared(CallShared(shared, space, owner, GTOS_SYS_SHARED_MEMORY_MAP, map) ==
                          GTOS_SHARED_MEMORY_ERR_LIMIT,
                      "shared mapping cap");
        const auto full = shared.Statistics();
        RequireShared(full.objects == objects && full.handles == handles && full.mappings == mappings &&
                      full.limitHits == 3, "three full tables");
        uint32_t last = 0;
        RequireShared(space.CopyFromUser(&last, map.result, sizeof(last)), "last mapping");
        const GtosSharedMemoryUnmapRequest unmap{version, last, page};
        RequireShared(CallShared(shared, space, owner, GTOS_SYS_SHARED_MEMORY_UNMAP, unmap) == 0 &&
                      CallShared(shared, space, owner, GTOS_SYS_SHARED_MEMORY_MAP, map) == 0,
                      "reuse released mapping");
        const uint32_t stale = objectHandles[objects - 1];
        RequireShared(shared.CloseForOwner(owner, stale) == 0 &&
                      CallShared(shared, space, owner, GTOS_SYS_SHARED_MEMORY_DUP, duplicate) > 0 &&
                      shared.CloseForOwner(owner, stale) == GTOS_SHARED_MEMORY_ERR_BAD_HANDLE,
                      "reuse handle slot without resurrecting stale id");
        asm volatile("movl %0, %%cr3" : : "r"(kernelDirectory) : "memory");
        RequireShared(space.Destroy(), "destroy capacity test address space");
        shared.ReclaimOwner(owner);
        if (browser) {
            const auto partial = shared.Statistics();
            RequireShared(partial.objects == 1 && partial.handles == 1 &&
                          partial.mappings == mappings - localMappings, "peer references survive reap");
            RequireShared(peer.Destroy(), "destroy peer");
            shared.ReclaimOwner(owner + 1);
        }
        const auto final = shared.Statistics();
        RequireShared(!final.objects && !final.handles && !final.mappings &&
                      final.peakObjects == objects && final.peakHandles == handles &&
                      final.peakMappings == mappings && final.limitHits == 3, "shared accounting");
        RequireShared(frames.getStatistics().freeFrames == baseline, "capacity test frame accounting");
        printf(browser ? (char*)"CONTENT SHARED BROWSER CAPACITY PASS\n"
             : content ? (char*)"CONTENT SHARED EXTENDED CAPACITY PASS\n"
                       : (char*)"CONTENT SHARED DEFAULT CAPACITY PASS\n");
    }
}

extern "C" void NativeProcessSmoke(void* multiboot, uint32_t magic) {
    GlobalDescriptorTable gdt;
    TaskManager tasks;
    InterruptsManager interrupts(0x20, &gdt, &tasks);
    SyscallHandler syscalls(&interrupts, 0x80);
    PhysicalMemoryManager frames;
    RequireShared(frames.initialize(multiboot, magic, (uint32_t)&kernel_start, (uint32_t)&kernel_end), "frames");
    KernelPaging paging;
    PagingConfig config = {(uint32_t)&kernel_start, (uint32_t)&kernel_end,
        (uint32_t)&kernel_readonly_start, (uint32_t)&kernel_readonly_end,
        (const MultibootInfo*)multiboot, 0, 0};
    RequireShared(paging.prepareIdentity(frames, config), "identity paging");
    NativeSharedMemory shared(frames);
    NativeRuntime runtime;
    RequireShared(runtime.AttachSharedMemory(shared) && runtime.PrepareStacks(paging, frames), "endpoint and stacks");
    RequireShared(paging.enable() && paging.sealForSharedProcessors(), "sealed paging template");
    TestSharedCapacity(paging, frames, false);
    TestSharedCapacity(paging, frames, true);
    TestSharedCapacity(paging, frames, true, &browserTables);
    RequireShared(runtime.Activate(tasks, gdt, paging, frames, NativeFpSse2), "native runtime");
    const uint32_t baseline = frames.getStatistics().freeFrames;
    Task ring0(&gdt, Ring0Task);
    RequireShared(tasks.AddTask(&ring0), "kernel peer");
    const auto* boot = static_cast<const MultibootInfo*>(multiboot);
    RequireShared((boot->flags & 8) && boot->moduleCount == 2, "two supplied ELF modules");
    const auto* modules = reinterpret_cast<const MultibootModule*>(boot->modules);
    interrupts.Activate();
    for (uint32_t mode = 0; mode < 2; ++mode) {
        const auto& module = modules[mode];
        RequireShared(module.end > module.start && module.end - module.start <= sizeof(image), "bounded ELF");
        const uint32_t bytes = module.end - module.start;
        for (uint32_t i = 0; i < bytes; ++i) image[i] = ((const uint8_t*)module.start)[i];
        uint32_t id = 0;
        RequireShared(runtime.CreateElf(image, bytes, id), "ELF admission");
        const NativeStatus status = WaitStopped(runtime, tasks, id);
        gtos_perfetto_probe::Record record = {};
        RequireShared(runtime.ReadMemory(id, gtos_perfetto_probe::RecordAddress, &record, sizeof(record)) &&
            record.version == 1 && record.mode == mode, "consumer record");
        RequireShared(status.observedCs == 0x23 && status.observedCr3 == status.directory &&
            status.directory != paging.getStatistics().directoryAddress, "CPL3 isolation");
        RequireShared(runtime.Reap() == 1 && frames.getStatistics().freeFrames == baseline,
            "Reap released tables and all backing frames");
        printf((char*)"CONTENT SHARED MEMORY RECORD mode="); printfHex32(mode);
        printf((char*)" checks="); printfHex32(record.checks);
        printf((char*)" failures="); printfHex32(record.failures);
        printf((char*)" exit="); printfHex32(status.exitCode);
        printf((char*)" vector="); printfHex32(status.faultVector);
        printf((char*)" error="); printfHex32(status.faultError);
        printf((char*)" free="); printfHex32(frames.getStatistics().freeFrames);
        printf((char*)" expected="); printfHex32(baseline);
        printf((char*)"\n");
        if (mode == 0) {
            RequireShared(record.stage == 2 && record.checks == 32 && !record.failures &&
                !status.exitCode && !status.faultVector, "alias semantics");
        } else {
            RequireShared(record.stage == 1 && record.checks == 2 && !record.failures &&
                record.fault_address >= ProcessAddressSpace::DynamicBase &&
                status.exitCode == 0x8000000EU && status.faultVector == 14 &&
                (status.faultError & 7) == 7 && status.faultAddress == record.fault_address,
                "write to read-only alias faulted");
        }
    }
    FinishShared(true);
}
