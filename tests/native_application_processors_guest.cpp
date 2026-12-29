#define NativeProcessSmoke NativeApplicationProcessorsUnusedBaseline
#define GTOS_NATIVE_PROCESS_REAL_ALLOCATOR
#include "native_process_smoke.cpp"
#undef GTOS_NATIVE_PROCESS_REAL_ALLOCATOR
#undef NativeProcessSmoke
#include <hardwarecommunication/cpu_work_pool.h>
#include <process/identity_abi.h>
#include <process/scheduling_abi.h>

extern "C" uint8_t ApplicationProbeStart[], ApplicationProbeEnd[];
#ifdef GTOS_TEST_PROCESS_SCHEDULING_CAPACITY
extern "C" uint32_t GtosUserWakeHits();
extern "C" uint32_t GtosCompletedFrameAudits();
#endif
static_assert(GTOS_SYS_PROCESS_IDENTITY == 0x4718, "probe syscall");
static_assert(GTOS_SYS_PROCESS_AVAILABLE_CPUS == 0x4719, "capacity syscall");
#ifdef GTOS_TEST_BROWSER_THREAD_CAPACITY
static_assert(GTOS_SYS_THREAD_SLOT_IDENTITY == 0x476d, "slot identity syscall");
static_assert(GTOS_IDENTITY_SLOT_SELECTOR == 0x4b && GTOS_IDENTITY_THREAD_SELECTOR == 0x43,
              "descriptor identity selectors");
asm(R"(
    .macro BrowserSlotIdentity
    movl $0x476d, %eax
    int $0x80
    movl %ebx, 28(%esi)
    movl %edx, 32(%esi)
    movl %eax, 36(%esi)
    xorl %eax, %eax
    movl $0x4b, %ecx
    lsll %ecx, %eax
    movl %eax, 40(%esi)
    xorl %eax, %eax
    movl $0x43, %ecx
    lsll %ecx, %eax
    movl %eax, 44(%esi)
    .endm
)");
#else
asm(".macro BrowserSlotIdentity\n.endm");
#endif
asm(R"(
    .pushsection .rodata
    .global ApplicationProbeStart
    .global ApplicationProbeEnd
ApplicationProbeStart:
    movl $0x40001000, %esi
    cmpl $0x177acced, (%esi)
    je 2f
1:
    movl $0x4718, %eax
    int $0x80
    movl %ebx, 12(%esi)
    xorl %ebx, %ebx
    xorl %ecx, %ecx
    movl $0x4719, %eax
    int $0x80
    movl %eax, 16(%esi)
    movl $1, %ebx
    movl $0x4719, %eax
    int $0x80
    movl %eax, 20(%esi)
    xorl %ebx, %ebx
    movl $1, %ecx
    movl $0x4719, %eax
    int $0x80
    movl %eax, 24(%esi)
    BrowserSlotIdentity
2:
    movl $1, %eax
    cpuid
    shrl $24, %ebx
    andl $31, %ebx
    btsl %ebx, 4(%esi)
    incl 8(%esi)
    cmpl $0x177acced, (%esi)
    je 2b
    testl $0xfffff, 8(%esi)
    jnz 2b
    jmp 1b
ApplicationProbeEnd:
    .popsection
)");

namespace {
    const uint32_t Code = 0x40000000, Data = 0x40001000, PageBytes = 4096;
    struct ApplicationProbe {
        uint32_t marker, cpus, progress, owner;
        uint32_t available, invalidAddress, invalidLength;
#ifdef GTOS_TEST_BROWSER_THREAD_CAPACITY
        uint32_t slot, threadId, slotError, descriptorSlot, descriptorThread;
#endif
    };
    alignas(4096) uint32_t applicationImage[3 * PageBytes / sizeof(uint32_t)];

    uint32_t AdmitApplication(NativeRuntime& runtime, uint32_t marker, bool expectAdmission=true) {
        const uint32_t codeBytes = ApplicationProbeEnd - ApplicationProbeStart;
        Require(codeBytes && codeBytes <= PageBytes, "bounded probe instructions");
        const uint32_t header[] = {0x464c457f, 0x00010101, 0, 0, 0x00030002,
            1, Code, 52, 0, 0, (32U << 16) | 52U, 2, 0};
        const uint32_t program[] = {
            1, PageBytes, Code, Code, codeBytes, codeBytes, 5, PageBytes,
            1, 2 * PageBytes, Data, Data, sizeof(ApplicationProbe), PageBytes, 6, PageBytes,
        };
        for (uint32_t i = 0; i < sizeof(header) / sizeof(header[0]); ++i)
            applicationImage[i] = header[i];
        for (uint32_t i = 0; i < sizeof(program) / sizeof(program[0]); ++i)
            applicationImage[13 + i] = program[i];
        auto* bytes = reinterpret_cast<uint8_t*>(applicationImage);
        for (uint32_t i = 0; i < codeBytes; ++i) bytes[PageBytes + i] = ApplicationProbeStart[i];
        applicationImage[2 * PageBytes / sizeof(uint32_t)] = marker;
        uint32_t id = 0;
        const NativeElfLaunchProfile profile{8, 2, ProcessAddressSpace::MaximumPages};
        const bool admitted = runtime.CreateContentElf(bytes, sizeof(applicationImage), id, profile,
                                                       NativeEnvironment());
        Require(admitted == expectAdmission, "trusted application obeys the thread slot limit");
        return id;
    }

    ApplicationProbe ReadApplication(NativeRuntime& runtime, uint32_t id, uint32_t marker) {
        ApplicationProbe record = {};
        Require(runtime.ReadMemory(id, Data, &record, sizeof(record)) && record.marker == marker,
                "same virtual address retains the original process data");
        return record;
    }

#ifdef GTOS_TEST_PROCESS_SCHEDULING_CAPACITY
    bool ReportsCapacity(const ApplicationProbe& record, uint32_t cpus) {
        return record.available == cpus &&
               record.invalidAddress == uint32_t(GTOS_ERR_BAD_STATE) &&
               record.invalidLength == uint32_t(GTOS_ERR_BAD_STATE);
    }
#endif

    void AwaitApplications(NativeRuntime& runtime, TaskManager& tasks, const uint32_t* ids,
                           const uint32_t* markers, uint32_t count) {
        Require(count == 2 || count == 3, "bounded fixture process count");
        const uint32_t deadline = tasks.Ticks() + 150;
        ApplicationProbe observed[3] = {};
        uint32_t workerMask = 0;
        bool everyOwner = false;
        do {
            WaitTicks(tasks, 1);
            for (uint32_t i = 0; i < count; ++i)
                observed[i] = ReadApplication(runtime, ids[i], markers[i]);
            workerMask = (observed[0].cpus | observed[1].cpus | observed[2].cpus) & ~1U;
            everyOwner = true;
            for (uint32_t i = 0; i < count; ++i) {
                everyOwner &= observed[i].owner == ids[i] && observed[i].progress;
#ifdef GTOS_TEST_PROCESS_SCHEDULING_CAPACITY
                everyOwner &= ReportsCapacity(observed[i], GTOS_PROCESS_AVAILABLE_CPUS_LIMIT);
#endif
            }
            if (everyOwner && (count == 2 ? workerMask != 0
                : (workerMask & (workerMask - 1)) && (observed[2].cpus & ~1U))) break;
        } while ((int32_t)(tasks.Ticks() - deadline) < 0);
        NativeStatus states[3] = {};
        printf((char*)"APPLICATION CPU MASKS");
        for (uint32_t i = 0; i < count; ++i) {
            const auto& state = states[i];
            Require(runtime.Status(ids[i], states[i]) && state.live &&
                    state.observedCr3 == state.directory && state.observedCs == 0x23,
                    "each root remains live with its own CPL3 frame");
            for (uint32_t j = 0; j < i; ++j)
                Require(state.directory != states[j].directory, "independent application CR3s");
            printf((char*)" "); printfHex32(observed[i].cpus);
        }
        printf((char*)"\n");
        Require(everyOwner && (count == 2 ? workerMask != 0
            : (workerMask & (workerMask - 1)) && (observed[2].cpus & ~1U)),
            "independent applications execute on available APs");
#ifdef GTOS_TEST_PROCESS_SCHEDULING_CAPACITY
        printf((char*)"APPLICATION AVAILABLE CPUS 00000008\n");
#endif
    }
}

extern "C" void NativeProcessSmoke(void* multiboot, uint32_t magic) {
    printf((char*)"APPLICATION PROCESSORS CROSS ROOT BOOT\n");
    GlobalDescriptorTable gdt;
    TaskManager tasks;
    InterruptsManager interrupts(0x20, &gdt, &tasks);
    SyscallHandler syscalls(&interrupts, 0x80);
    const auto* boot = static_cast<const MultibootInfo*>(multiboot);
    const uint32_t limit = ((boot->memUpper + 2047) / 1024) * 1024 * 1024;
    CpuManager cpu;
    cpu.Detect(limit);
    Require(cpu.DetectedLogicalProcessors() == 8, "eight firmware CPUs");
    PhysicalMemoryManager frames;
    Require(frames.initialize(multiboot, magic, (uint32_t)&kernel_start, (uint32_t)&kernel_end,
                0, 0, CpuManager::PaeAddressBits()) && frames.getHighStatistics().freeFrames,
            "physical memory above 4 GiB");
    CpuStartup startup;
    CpuWorkPool pool;
    Require(startup.Prepare(cpu.GetInfo(), frames, limit) && pool.Prepare(startup, frames, true, true),
            "prepare APs with private hardware contexts");
    KernelPaging paging;
    const PagingDeviceRange device = {0xFEE00000, 4096};
    const PagingConfig config = {(uint32_t)&kernel_start, (uint32_t)&kernel_end,
        (uint32_t)&kernel_readonly_start, (uint32_t)&kernel_readonly_end, boot, &device, 1};
    NativeRuntime runtime;
    Require(paging.prepareIdentity(frames, config, true) &&
#ifdef GTOS_TEST_BROWSER_THREAD_CAPACITY
                runtime.PrepareStacks(paging, frames, true, true),
#else
                runtime.PrepareStacks(paging, frames, true),
#endif
            "PAE template and native stacks");
    Require(pool.Start(paging) && pool.GetReport().readyWorkers == 7 && paging.enable() &&
            runtime.Activate(tasks, gdt, paging, frames, NativeFpSse2, true), "activate native scheduler on eight CPUs");
    const uint32_t baseline = frames.getStatistics().freeFrames;
#ifdef GTOS_TEST_PROCESS_SCHEDULING_CAPACITY
    static ProcessAddressSpace large;
    const uint32_t count = 8193;
    Require(large.PrepareContent(paging, frames, count, ProcessAddressSpace::DynamicLimit)
            && large.MapNewRange(ProcessAddressSpace::UserBase, count * 4096, false)
            && large.Seal(), "large PAE mapping on the shared kernel template");
    const auto root = reinterpret_cast<const uint64_t*>(large.DirectoryAddress());
    const auto user = reinterpret_cast<const uint64_t*>((uint32_t)root[1] & ~4095U);
    auto last = reinterpret_cast<volatile uint64_t*>((uint32_t)user[16] & ~4095U);
    Require(last[0] && !last[1], "one owned page in the final table");
    last[1] = 0x20;
    Require(!large.Seal() && large.GetLastError() == ProcessMemoryBadMapping,
            "unowned nonzero leaf rejected while frame pass runs");
    last[1] = 0;
    const uint64_t leaf = last[0];
    last[0] |= 2;
    Require(!large.Destroy() && large.GetLastError() == ProcessMemoryBadMapping,
            "changed permission blocks reclamation");
    last[0] = leaf;
    const uint32_t frame = (uint32_t)leaf & ~4095U;
    Require(frames.free(frame) && !large.Seal() && large.GetLastError() == ProcessMemoryBadMapping,
            "lost allocation rejected even with a matching PTE");
    uint32_t restored = 0;
    Require(frames.allocate(restored) && restored == frame, "restore frame before reclaim");
    Require(large.Seal() && large.Destroy() && frames.getStatistics().freeFrames == baseline
            && GtosCompletedFrameAudits(), "worker validates frames, joins on errors and before reclaim");
    printf((char*)"APPLICATION FRAME AUDITS ");
    printfHex32(GtosCompletedFrameAudits());
    printf((char*)"\n");
#endif
    const uint32_t markers[] = {0x11223344, 0x55667788, 0xa1b2c3d4};
    uint32_t ids[3] = {};
#ifdef GTOS_TEST_BROWSER_THREAD_CAPACITY
    constexpr uint32_t capacity = NativeBrowserThreadSlots;
    uint32_t occupants[capacity];
    for (uint32_t i = 0; i < capacity - 2; ++i)
        occupants[i] = AdmitApplication(runtime, i);
    ids[0] = AdmitApplication(runtime, markers[0]);
    ids[1] = AdmitApplication(runtime, markers[1]);
    Require(runtime.OccupiedSlots() == capacity &&
                AdmitApplication(runtime, markers[2], false) == 0,
            "last browser slot is usable and one past capacity is refused");
    const auto full = runtime.Statistics();
    Require(capacity > 384 && full.peakSlots == capacity && full.slotLimitHits == 1 &&
            !full.processThreadLimitHits && !full.schedulerRefusals,
            "browser slot exhaustion is distinct from scheduler and per-process refusal");
    const uint32_t high = occupants[384];
    Require(runtime.RequestExit(high, 0) && runtime.Reap() == 1 &&
            runtime.OccupiedSlots() == capacity - 1, "release one high slot in a full browser");
    occupants[384] = AdmitApplication(runtime, 384);
    NativeRuntime::SlotObservation reused;
    Require(occupants[384] != high && !runtime.RequestExit(high, 0) &&
            runtime.ObserveSlot(occupants[384], reused) && reused.index == 384 &&
            runtime.OccupiedSlots() == capacity, "reuse the first slot above the old limit");
    printf((char*)"APPLICATION BROWSER SLOTS TESTED ");
    printfHex32(capacity); printf((char*)"\n");
    for (uint32_t i = 0; i < capacity - 2; ++i)
        Require(runtime.RequestExit(occupants[i], 0), "request removal of the low-slot process");
    Require(runtime.Reap() == capacity - 2 && runtime.OccupiedSlots() == 2,
            "reap the low slots while retaining both high-slot roots");
    const auto released = runtime.Statistics();
    Require(released.peakSlots == capacity && released.created - released.reaped == 2,
            "reaping releases slot ownership without losing the peak");
#else
    ids[0] = AdmitApplication(runtime, markers[0]);
    ids[1] = AdmitApplication(runtime, markers[1]);
#endif
    asm volatile("outb %0,$0x43" :: "a"((uint8_t)0x36));
    asm volatile("outb %0,$0x40" :: "a"((uint8_t)(GTOS_CLOCK_PIT_DIVISOR & 255)));
    asm volatile("outb %0,$0x40" :: "a"((uint8_t)(GTOS_CLOCK_PIT_DIVISOR >> 8)));
    interrupts.Activate();
#ifdef GTOS_TEST_PROCESS_SCHEDULING_CAPACITY
    WaitTicks(tasks, 15);
    Require(!GtosUserWakeHits(), "no user wake before AP admission");
    for (uint32_t i = 0; i < 2; ++i)
        Require(ReportsCapacity(ReadApplication(runtime, ids[i], markers[i]), 1),
                "only BSP is available to native applications before AP admission");
    printf((char*)"APPLICATION AVAILABLE CPUS 00000001\n");
#endif
    Require(runtime.EnableApplicationProcessors(pool, 7) == 7, "enable seven application processors");
    AwaitApplications(runtime, tasks, ids, markers, 2);
#ifdef GTOS_TEST_BROWSER_THREAD_CAPACITY
    for (uint32_t i = 0; i < 2; ++i) {
        const auto identity = ReadApplication(runtime, ids[i], markers[i]);
        Require(identity.slot == 0 && identity.threadId == ids[i] && identity.threadId >= capacity - 1
                && identity.slotError == 0 && identity.descriptorSlot == identity.slot + 1
                && identity.descriptorThread == identity.threadId,
                "high kernel slots preserve separate process-local identities");
    }
    printf((char*)"APPLICATION BROWSER SLOT CAPACITY PASS\n");
#endif
    ids[2] = AdmitApplication(runtime, markers[2]);
    AwaitApplications(runtime, tasks, ids, markers, 3);
    // A CPU mask records dispatch, which can precede the first timer trap.
    auto ap = runtime.ApplicationProcessorStatistics();
    const uint32_t preemptionDeadline = tasks.Ticks() + 30;
    while (!(ap.entered && ap.systemCalls) && !ap.failures && !ap.faults
           && (int32_t)(tasks.Ticks() - preemptionDeadline) < 0) {
        WaitTicks(tasks, 1);
        ap = runtime.ApplicationProcessorStatistics();
    }
    Require(ap.entered && ap.systemCalls && !ap.failures && !ap.faults,
            "real AP syscall relay without failure");
    Require(runtime.RequestExit(ids[1], 12) && runtime.Reap() == 1, "recall and reap one live root");
    Require(runtime.RequestExit(ids[2], 13) && runtime.RequestExit(ids[0], 11) && runtime.Reap() == 2 &&
            !runtime.OccupiedSlots() && frames.getStatistics().freeFrames == baseline,
            "all process mappings and leases reclaimed");

#ifdef GTOS_TEST_PROCESS_SCHEDULING_CAPACITY
    const uint32_t relayWakes = GtosUserWakeHits();
    Require(relayWakes, "a published application leaves the idle poll early");
#endif

    // Keep one root for each lane. Once in user mode these two probes do
    // not trap on their own, so a fresh preemption must come from the kernel.
    const auto beforeCompute = runtime.ApplicationProcessorStatistics();
    const uint32_t compute = 0x177acced;
    ids[0] = AdmitApplication(runtime, compute);
    ids[1] = AdmitApplication(runtime, compute);
    const uint32_t computeDeadline = tasks.Ticks() + 150;
    do {
        WaitTicks(tasks, 1);
        ap = runtime.ApplicationProcessorStatistics();
    } while (ap.preemptions == beforeCompute.preemptions && !ap.failures && !ap.faults
            && (int32_t)(tasks.Ticks() - computeDeadline) < 0);
    Require(ap.preemptions > beforeCompute.preemptions && ap.entered > beforeCompute.entered &&
            ap.systemCalls == beforeCompute.systemCalls && !ap.failures && !ap.faults,
            "real AP clock preempts a user process that has not trapped");
    const auto firstCompute = ReadApplication(runtime, ids[0], compute);
    const auto secondCompute = ReadApplication(runtime, ids[1], compute);
    Require((firstCompute.cpus | secondCompute.cpus) & ~1U, "compute-only root ran on an AP");
    Require(runtime.RequestExit(ids[0], 14) && runtime.RequestExit(ids[1], 15) &&
            runtime.Reap() == 2 && !runtime.OccupiedSlots() && frames.getStatistics().freeFrames == baseline,
            "compute-only roots release all mappings and leases");
#ifdef GTOS_TEST_PROCESS_SCHEDULING_CAPACITY
    Require(GtosUserWakeHits() > relayWakes, "a fresh compute dispatch leaves the idle poll early");
    printf((char*)"APPLICATION WAKE HITS ");
    printfHex32(GtosUserWakeHits());
    printf((char*)"\n");
#endif
    printf((char*)"APPLICATION CPU-ONLY PREEMPTION PASS ");
    printfHex32(ap.preemptions - beforeCompute.preemptions);
    printf((char*)"\n");
    printf((char*)"APPLICATION COMPUTE COUNTERS ");
    printfHex32(ap.entered); printf((char*)" ");
    printfHex32(ap.systemCalls); printf((char*)" ");
    printfHex32(ap.preemptions); printf((char*)" ");
    printfHex32(ap.faults); printf((char*)" ");
    printfHex32(ap.failures); printf((char*)"\n");
    printf((char*)"APPLICATION PROCESSORS CROSS ROOT PASS\n");
    Finish(true);
}
