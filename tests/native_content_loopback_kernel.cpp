#define NativeProcessSmoke ContentLoopbackUnusedBaseline
#include "native_process_smoke.cpp"
#undef NativeProcessSmoke
#include <drivers/ata.h>
#include <process/native_files.h>
#include <storage/content_volume_layout.h>
#include <storage/filestore.h>
#include "../apps/native_content_build/gtos-platform/probe/memory_record.h"
#include <memory/criticalsection.h>
#include <process/native_events.h>
#include <process/native_loopback.h>
#include <process/native_shared_memory.h>

namespace {
    uint8_t image[65536];
    constexpr NativeElfLaunchProfile connectedProfile{32, 2, 256};

    struct ModuleSource {
        const uint8_t* data;
        uint32_t bytes, reads, closes, refuseAtRead, refusedReads;
        bool refuseClose;
        static bool Read(void* context, uint32_t offset, void* output, uint32_t count) {
            auto& source = *static_cast<ModuleSource*>(context);
            if (source.closes || offset > source.bytes || count > source.bytes - offset) return false;
            ++source.reads;
            if (source.reads == source.refuseAtRead) {
                ++source.refusedReads;
                return false;
            }
            auto* target = static_cast<uint8_t*>(output);
            for (uint32_t i = 0; i < count; ++i) target[i] = source.data[offset + i];
            return true;
        }
        static bool Close(void* context) {
            auto& source = *static_cast<ModuleSource*>(context);
            return ++source.closes == 1 && !source.refuseClose;
        }
    };

    struct QueueFixture {
        ModuleSource source;
        NativeContentChild result;
        uint32_t calls;
        static int32_t Boot(void* context, NativeRuntime& runtime, uint32_t parent,
            const NativeEnvironment& environment, NativeContentPolicy policy, NativeContentChild& child) {
            auto& fixture = *static_cast<QueueFixture*>(context);
            ++fixture.calls;
            fixture.source.reads = fixture.source.closes = 0;
            if (!runtime.CreateConnectedContentElfFile(parent, ModuleSource::Read, ModuleSource::Close,
                    &fixture.source, fixture.source.bytes, child, connectedProfile, environment, nullptr, policy))
                return GTOS_CONTENT_LAUNCH_ERR_EXEC;
            fixture.result = child;
            return 0;
        }
    };

    bool PairEnvironment(NativeEnvironment& input, uint32_t local, uint32_t remote) {
        const char digits[] = "0123456789abcdef";
        char data[] = "GTOS_TEST_LOOPBACK_PAIR=0000000000000000";
        constexpr unsigned first = sizeof(data) - 17;
        for (unsigned i = 0; i < 8; ++i) {
            data[first + i] = digits[(local >> (28 - 4 * i)) & 15];
            data[first + 8 + i] = digits[(remote >> (28 - 4 * i)) & 15];
        }
        return input.Assign(data, sizeof(data));
    }

    void WaitReady(NativeRuntime& runtime, TaskManager& tasks, uint32_t id, unsigned stage = 1) {
        gtos_perfetto_probe::Record record = {};
        const uint32_t start = tasks.Ticks();
        do {
            Require(runtime.ReadMemory(id, gtos_perfetto_probe::RecordAddress, &record, sizeof(record)),
                "loopback initial state");
            if (record.stage == stage) return;
            WaitTicks(tasks, 1);
        } while (tasks.Ticks() - start < 80);
        Require(false, "loopback consumer ready");
    }

    void CheckPairCapacity(NativeLoopback& loopback, uint32_t socketLimit) {
        constexpr uint32_t firstOwner = 1000, secondOwner = 2000;
        NativeLoopback::Pair last = {};
        for (uint32_t i = 0; i < socketLimit / 2; ++i)
            Require(loopback.CreatePair(firstOwner + i, secondOwner + i, last), "fill pair capacity");
        NativeLoopback::Pair pair{1, 1};
        Require(!loopback.CreatePair(300, 400, pair) && !pair.first && !pair.second,
            "full pool cannot publish a pair");
        loopback.ReclaimOwner(firstOwner);
        Require(!loopback.CreatePair(300, 400, pair) && !pair.first && !pair.second,
            "one free socket cannot publish half a pair");
        loopback.ReclaimOwner(secondOwner);
        Require(loopback.CreatePair(300, 400, pair) && pair.first == last.second + 1 &&
            pair.second == pair.first + 1, "failed reservation did not consume a handle");
        for (uint32_t i = 1; i < socketLimit / 2; ++i) {
            loopback.ReclaimOwner(firstOwner + i);
            loopback.ReclaimOwner(secondOwner + i);
        }
        loopback.ReclaimOwner(300);
        loopback.ReclaimOwner(400);
    }

    void CheckBorrowedImage(NativeRuntime& runtime, TaskManager& tasks, PhysicalMemoryManager& frames,
                            NativeEvents& events, uint32_t owner, ModuleSource module) {
        const uint32_t baseline = frames.getStatistics().freeFrames;
        NativeEnvironment environment;
        const void* identity = module.data;
        Elf32LoadPlan plan = {};
        Elf32Error error;
        Require(ValidateContentElf32File(ModuleSource::Read, &module, module.bytes, plan, error,
                    connectedProfile.imagePageLimit), "shared file image plan");
        uint32_t sharedPages = 0;
        for (uint32_t i = 0; i < plan.segmentCount; ++i) {
            const Elf32LoadSegment& segment = plan.segments[i];
            if (!(segment.flags & Elf32Write))
                sharedPages += ((segment.virtualAddress & 4095) + segment.memorySize + 4095) / 4096;
        }
        uint32_t parent;
        {
            InterruptGuard guard;
            const int32_t event = events.CreateForOwner(owner, 0, GTOS_EVENT_RIGHT_WAIT);
            Require(event > 0 && PairEnvironment(environment, event, event + 1),
                "share test root can wait in CPL3 with its own event");
            Require(sharedPages && runtime.CreateContentElfFile(ModuleSource::Read, ModuleSource::Close,
                    &module, module.bytes, parent, connectedProfile, environment, identity) &&
                module.closes == 1 && owner == parent, "shared image root admission");
        }
        WaitReady(runtime, tasks, parent);

        InterruptGuard guard;
        const uint32_t liveFrames = frames.getStatistics().freeFrames;
        const auto start = [&](ModuleSource& source, NativeContentChild& child, const void* imageIdentity) {
            source.reads = source.closes = 0;
            return runtime.CreateConnectedContentElfFile(parent, ModuleSource::Read, ModuleSource::Close,
                &source, source.bytes, child, connectedProfile, environment, imageIdentity);
        };
        NativeContentChild control = {};
        ModuleSource copied = module;
        Require(start(copied, control, nullptr) && copied.closes == 1, "ordinary file child admission");
        const uint32_t copiedCost = liveFrames - frames.getStatistics().freeFrames;
        Require(runtime.RequestExit(control.id, 12) && runtime.Reap(true) == 1 &&
            frames.getStatistics().freeFrames == liveFrames, "ordinary file child reclaimed");

        ModuleSource closeFailure = module;
        closeFailure.refuseClose = true;
        NativeContentChild refused = {};
        Require(!start(closeFailure, refused, identity) && closeFailure.closes == 1 &&
            closeFailure.reads < copied.reads && !refused.id && !refused.channel &&
            frames.getStatistics().freeFrames == liveFrames && runtime.OccupiedSlots() == 1,
            "shared file close failure releases borrowed mappings");

        ModuleSource firstFile = module, secondFile = module;
        NativeContentChild first = {}, second = {};
        Require(start(firstFile, first, identity) && firstFile.closes == 1 &&
            firstFile.reads == closeFailure.reads && copiedCost > sharedPages &&
            liveFrames - frames.getStatistics().freeFrames == copiedCost - sharedPages,
            "child borrows exactly the read-only image pages");
        Require(start(secondFile, second, identity) && secondFile.closes == 1 &&
            secondFile.reads == firstFile.reads &&
            liveFrames - frames.getStatistics().freeFrames == 2 * (copiedCost - sharedPages),
            "two children independently retain the immutable image");
        gtos_perfetto_probe::Record data = {};
        Require(runtime.ReadMemory(first.id, gtos_perfetto_probe::RecordAddress, &data, sizeof(data)) &&
            data.version == 1 && data.mode == 8 && data.stage == 0 &&
            runtime.ReadMemory(parent, gtos_perfetto_probe::RecordAddress, &data, sizeof(data)) &&
            data.stage == 1, "writable child data is loaded from the file and stays private");
        Require(runtime.RequestExit(first.id, 13) && runtime.Reap(true) == 1 &&
            liveFrames - frames.getStatistics().freeFrames == copiedCost - sharedPages,
            "child-only reap retains the remaining image mappings");
        NativeStatus status = {};
        Require(runtime.RequestExit(parent, 14) && runtime.Status(second.id, status) && status.live &&
            runtime.Reap() == 2 && runtime.Status(second.id, status) && status.reaped &&
            status.exitCode == 0xF004 && frames.getStatistics().freeFrames == baseline &&
            !events.Statistics().handles && !events.Statistics().objects,
            "parent exit reaps the live child before returning the borrowed frames");
        printf("CONTENT FILE IMAGE SHARING PASS private_data=1 close_rollback=1 parent_exit=1\n");
    }

    NativeStatus CheckConnectedExit(NativeRuntime& runtime, TaskManager& tasks, uint32_t id,
        unsigned mode, unsigned checks = 4, uint32_t exitCode = 0) {
        const NativeStatus status = WaitStopped(runtime, tasks, id);
        gtos_perfetto_probe::Record record = {};
        Require(runtime.ReadMemory(id, gtos_perfetto_probe::RecordAddress, &record, sizeof(record)) &&
            record.version == 1 && record.mode == mode && record.stage == 2 && record.checks == checks &&
            !record.failures && status.exitCode == exitCode && !status.faultVector && status.observedCs == 0x23,
            "connected child launch and exchange");
        return status;
    }
}

extern "C" void NativeProcessSmoke(void* multiboot, uint32_t magic) {
    GlobalDescriptorTable gdt;
    TaskManager tasks;
    InterruptsManager interrupts(0x20, &gdt, &tasks);
    SyscallHandler syscalls(&interrupts, 0x80);
    PhysicalMemoryManager frames;
    Require(frames.initialize(multiboot, magic, (uint32_t)&kernel_start,
        (uint32_t)&kernel_end), "loopback frames");
    KernelPaging paging;
    PagingConfig config = {(uint32_t)&kernel_start, (uint32_t)&kernel_end,
        (uint32_t)&kernel_readonly_start, (uint32_t)&kernel_readonly_end,
        (const MultibootInfo*)multiboot, 0, 0};
    Require(paging.prepareIdentity(frames, config), "loopback paging");
    NativeLoopback loopback;
    NativeEvents events;
    NativeSharedMemory shared(frames);
    gtos::drivers::AdvancedTechnologyAttachment disk(0x1f0, true);
    gtos::storage::FileStore store;
    NativeFiles files(store, GTOS_CHROMIUM_PROFILE_DIRECTORY);
    Require(disk.Identify() && disk.SectorCount() == 2064 &&
        store.Format(&disk, 8, 2048) == 0 && store.Mount(&disk, 8, 2048) == 0,
        "dedicated renderer resource test volume");
    Require(store.MakeDirectory(GTOS_CONTENT_ASSET_DIRECTORY) == 0 &&
        store.MakeDirectory(GTOS_CHROMIUM_PROFILE_DIRECTORY) == 0, "create separated resource paths");
    const char* const paths[] = {GTOS_CONTENT_ASSET_DIRECTORY "/icudtl.dat",
                                 GTOS_CONTENT_ASSET_DIRECTORY "/Roboto-Regular.ttf",
                                 GTOS_CONTENT_ASSET_DIRECTORY "/Roboto-LICENSE.txt",
                                 GTOS_CHROMIUM_PROFILE_DIRECTORY "/Preferences"};
    for (const char* path : paths) {
        constexpr uint32_t owner = 0x80000000U;
        const int handle = store.Open(owner, path, gtos::storage::FileStore::Write |
                                                    gtos::storage::FileStore::Create);
        Require(handle > 0 && store.WriteFile(owner, handle, "FR", 2) == 2 &&
            store.Close(owner, handle) == 0, "seed distinct asset and profile paths");
    }
    NativeRuntime runtime;
    Require(runtime.AttachFiles(files) && runtime.AttachLoopback(loopback) && !runtime.AttachLoopback(loopback) &&
        loopback.AttachEvents(events) && runtime.AttachEvents(events) &&
        loopback.AttachFiles(files) && !loopback.AttachFiles(files) &&
        loopback.AttachSharedMemory(shared) && runtime.AttachSharedMemory(shared) &&
        runtime.PrepareStacks(paging, frames, true), "loopback endpoint");
    Require(paging.enable() && paging.sealForSharedProcessors(), "loopback sealed paging");
    Require(runtime.Activate(tasks, gdt, paging, frames, NativeFpSse2, true),
        "loopback runtime");
    const uint32_t baseline = frames.getStatistics().freeFrames;
    Task ring0(&gdt, Ring0Task);
    Require(tasks.AddTask(&ring0), "loopback kernel peer");
    const auto* boot = static_cast<const MultibootInfo*>(multiboot);
    Require((boot->flags & 8) && boot->moduleCount == 9, "nine loopback consumers");
    const auto* modules = reinterpret_cast<const MultibootModule*>(boot->modules);
    auto moduleSource = [&](unsigned mode) {
        const auto& module = modules[mode];
        const uint32_t bytes = module.end - module.start;
        Require(module.end > module.start && bytes <= sizeof(image), "loopback bounded ELF");
        return ModuleSource{reinterpret_cast<const uint8_t*>(module.start), bytes, 0, 0, 0, 0, false};
    };
    auto admit = [&](unsigned mode, const NativeEnvironment* environment = nullptr) {
        const ModuleSource source = moduleSource(mode);
        for (uint32_t i = 0; i < source.bytes; ++i) image[i] = source.data[i];
        uint32_t id = 0;
        bool ready;
        if (mode == 4 || mode == 6) {
            Require(environment, "connected parent has a launch environment");
            ready = runtime.CreateContentElf(image, source.bytes, id, connectedProfile, *environment);
        } else if (environment) {
            ready = runtime.CreateElf(image, source.bytes, id, *environment);
        } else {
            ready = runtime.CreateElf(image, source.bytes, id);
        }
        Require(ready, "loopback admission");
        return id;
    };
    const uint32_t server = admit(0);
    interrupts.Activate();
    WaitReady(runtime, tasks, server);
    gtos_perfetto_probe::Record serverRecord = {};
    const uint32_t client = admit(1);
    const NativeStatus serverStatus = WaitStopped(runtime, tasks, server);
    Require(runtime.ReadMemory(server, gtos_perfetto_probe::RecordAddress,
        &serverRecord, sizeof(serverRecord)) && serverRecord.version == 1 &&
        serverRecord.mode == 0 && serverRecord.stage == 2 && serverRecord.checks == 6 && !serverRecord.failures &&
        !serverStatus.exitCode && !serverStatus.faultVector && serverStatus.observedCs == 0x23,
        "loopback server CPL3 and transferred payload");
    Require(runtime.Reap() == 1, "loopback server cleanup");
    const NativeStatus clientStatus = WaitStopped(runtime, tasks, client);
    gtos_perfetto_probe::Record clientRecord = {};
    Require(runtime.ReadMemory(client, gtos_perfetto_probe::RecordAddress, &clientRecord,
        sizeof(clientRecord)) && clientRecord.version == 1 && clientRecord.mode == 1 && clientRecord.stage == 2 &&
        clientRecord.checks == 9 && !clientRecord.failures &&
        !clientStatus.exitCode && !clientStatus.faultVector && clientStatus.observedCs == 0x23 &&
        clientStatus.directory != serverStatus.directory, "loopback client CPL3 and service ownership");
    const uint32_t reaped = runtime.Reap();
    Require(reaped == 1 && frames.getStatistics().freeFrames == baseline,
        "loopback exact frames after both reaps");

    // This observer is the only admitting caller. Bind each upcoming owner
    // before it runs, and pass the two handles through the launch environment.
    NativeLoopback::Pair pair{1, 1};
    Require(!loopback.CreatePair(0, client + 1, pair) && !pair.first && !pair.second &&
        !loopback.CreatePair(client + 1, client + 1, pair) && !pair.first && !pair.second,
        "zero and identical pair owners refused");
    Require(loopback.CreatePair(client + 1, client + 2, pair) && pair.first && pair.second,
        "private pair admission");
    NativeEnvironment environment;
    Require(PairEnvironment(environment, pair.first, pair.second), "private sender environment");
    const uint32_t sender = admit(2, &environment);
    Require(sender == client + 1, "sender owns its prebound endpoint");
    WaitReady(runtime, tasks, sender);
    Require(PairEnvironment(environment, pair.second, pair.first), "private receiver environment");
    const uint32_t receiver = admit(3, &environment);
    Require(receiver == client + 2, "receiver owns its prebound endpoint");
    const NativeStatus senderStatus = WaitStopped(runtime, tasks, sender);
    gtos_perfetto_probe::Record senderRecord = {};
    Require(runtime.ReadMemory(sender, gtos_perfetto_probe::RecordAddress,
        &senderRecord, sizeof(senderRecord)) && senderRecord.version == 1 && senderRecord.mode == 2 &&
        senderRecord.stage == 2 && senderRecord.checks == 17 && !senderRecord.failures &&
        !senderStatus.exitCode && !senderStatus.faultVector && senderStatus.observedCs == 0x23,
        "paired sender CPL3, bounded queue and half close");
    const uint32_t pairedReaped = runtime.Reap();
    const NativeStatus receiverStatus = WaitStopped(runtime, tasks, receiver);
    gtos_perfetto_probe::Record receiverRecord = {};
    Require(runtime.ReadMemory(receiver, gtos_perfetto_probe::RecordAddress,
        &receiverRecord, sizeof(receiverRecord)) && receiverRecord.version == 1 &&
        receiverRecord.mode == 3 && receiverRecord.stage == 2 && receiverRecord.checks == 20 &&
        !receiverRecord.failures && !receiverStatus.exitCode && !receiverStatus.faultVector &&
        receiverStatus.observedCs == 0x23 && receiverStatus.directory != senderStatus.directory,
        "paired receiver CPL3 and transferred private payload");
    Require(pairedReaped == 1 && runtime.Reap() == 1 && frames.getStatistics().freeFrames == baseline,
        "private pair exact frames after both reaps");
    Require(!store.OpenCount(), "closing the receiving endpoint releases its queued file");
    constexpr uint32_t fileObserver = 0x80000000U;
    const int transferred = store.Open(fileObserver, GTOS_CHROMIUM_PROFILE_DIRECTORY "/Preferences",
                                       gtos::storage::FileStore::Read);
    char contents[4] = {};
    Require(transferred > 0 && store.ReadFile(fileObserver, transferred, contents, sizeof(contents)) == 3 &&
        contents[0] == 'F' && contents[1] == 'R' && contents[2] == '!' &&
        store.Close(fileObserver, transferred) == 0, "write through transferred file is committed");

    uint32_t parent = 0;
    NativeContentChild launched = {};
    {
        InterruptGuard guard;
        NativeLoopback::Pair marker;
        Require(loopback.CreatePair(91, 92, marker), "reserve handle sequence control");
        loopback.CloseForOwner(91, marker.first);
        loopback.CloseForOwner(92, marker.second);
        // Each of the two failed launches consumes a pair of
        // handles. The parent learns the successful launch's pair.
        const uint32_t parentHandle = marker.second + 5, childHandle = parentHandle + 1;
        Require(PairEnvironment(environment, parentHandle, childHandle), "connected parent environment");
        parent = admit(4, &environment);
        Require(PairEnvironment(environment, childHandle, parentHandle), "connected child test argument");
        ModuleSource stale = moduleSource(5);
        Require(!runtime.CreateConnectedContentElfFile(receiver, ModuleSource::Read, ModuleSource::Close,
            &stale, stale.bytes, launched, connectedProfile, environment) &&
            !stale.reads && stale.closes == 1 && !launched.id && !launched.channel,
            "retired parent cannot start child");
        ModuleSource headers = moduleSource(5);
        Elf32LoadPlan plan;
        Elf32Error validation;
        Require(ValidateContentElf32File(ModuleSource::Read, &headers, headers.bytes, plan,
                    validation, connectedProfile.imagePageLimit) && headers.reads,
            "measure file validation before segment reads");
        const uint32_t parentFrames = frames.getStatistics().freeFrames;
        const uint32_t parentSlots = runtime.OccupiedSlots();
        ModuleSource interrupted = moduleSource(5);
        interrupted.refuseAtRead = headers.reads + 2;
        Require(!runtime.CreateConnectedContentElfFile(parent, ModuleSource::Read, ModuleSource::Close,
            &interrupted, interrupted.bytes, launched, connectedProfile, environment) &&
            interrupted.reads == interrupted.refuseAtRead && interrupted.refusedReads == 1 &&
            interrupted.closes == 1 && !launched.id && !launched.channel &&
            frames.getStatistics().freeFrames == parentFrames && runtime.OccupiedSlots() == parentSlots,
            "payload read failure after one transfer rolls back child pages and slot");
        printf("CONTENT CONNECTED CHILD READ ROLLBACK PASS\n");
        ModuleSource rejected = moduleSource(5);
        rejected.refuseClose = true;
        Require(!runtime.CreateConnectedContentElfFile(parent, ModuleSource::Read, ModuleSource::Close,
            &rejected, rejected.bytes, launched, connectedProfile, environment) &&
            rejected.reads && rejected.closes == 1 && !launched.id && !launched.channel &&
            frames.getStatistics().freeFrames == parentFrames,
            "file close failure rolls back connected child");
        ModuleSource source = moduleSource(5);
        Require(runtime.CreateConnectedContentElfFile(parent, ModuleSource::Read, ModuleSource::Close,
            &source, source.bytes, launched, connectedProfile, environment) && source.reads &&
            source.closes == 1 && launched.id && launched.channel == parentHandle,
            "connect a child during actual file ELF admission");
    }
    const NativeStatus parentStatus = CheckConnectedExit(runtime, tasks, parent, 4, 20);
    const NativeStatus childStatus = CheckConnectedExit(runtime, tasks, launched.id, 5, 14);
    Require(parentStatus.directory != childStatus.directory && runtime.Reap() == 2 &&
        frames.getStatistics().freeFrames == baseline, "connected child exact final accounting");

    QueueFixture queue{moduleSource(7), {}, 0};
    uint32_t queueParent;
    {
        InterruptGuard guard;
        NativeEnvironment empty;
        queueParent = admit(6, &empty);
        Require(!runtime.EnableContentChildLaunch(parent, QueueFixture::Boot, &queue) &&
            runtime.EnableContentChildLaunch(queueParent, QueueFixture::Boot, &queue) &&
            !runtime.EnableContentChildLaunch(queueParent, QueueFixture::Boot, &queue),
            "only one live root can enable launch broker");
    }
    WaitReady(runtime, tasks, queueParent);
    Require(!queue.calls && !queue.source.reads, "queued request does not load in the trap");
    runtime.ServiceContentChildLaunch();
    runtime.ServiceContentChildLaunch();
    Require(queue.calls == 1 && queue.result.id && queue.result.channel &&
        queue.source.reads && queue.source.closes == 1, "boot context consumes each launch once");
    const NativeContentChild firstChild = queue.result;
    const NativeStatus queueChildStatus = CheckConnectedExit(runtime, tasks, firstChild.id, 7, 29);
    Require(runtime.Reap(true) == 1, "first child reaped while browser remains live");
    NativeRuntime::SlotObservation firstSlot = {}, secondSlot = {};
    Require(runtime.ObserveSlot(firstChild.id, firstSlot) && !firstSlot.occupied && firstSlot.reaped,
        "first child leaves its actual native slot");
    WaitReady(runtime, tasks, queueParent, 3);
    runtime.ServiceContentChildLaunch();
    Require(queue.calls == 2 && queue.result.id > firstChild.id && queue.source.closes == 1 &&
        runtime.ObserveSlot(queue.result.id, secondSlot) && secondSlot.occupied &&
        secondSlot.index == firstSlot.index, "second child reuses the first child's slot");
    const NativeStatus secondChildStatus = CheckConnectedExit(runtime, tasks, queue.result.id, 7, 8, 42);
    Require(runtime.Reap(true) == 1, "terminated child reaped while browser remains live");
    const NativeStatus queueParentStatus = CheckConnectedExit(runtime, tasks, queueParent, 6, 44);
    gtos_perfetto_probe::Record queueProof = {};
    Require(runtime.ReadMemory(queueParent, gtos_perfetto_probe::RecordAddress, &queueProof, sizeof(queueProof)) &&
        queueProof.base == firstChild.id && queueProof.fault_address == firstChild.channel &&
        queueParentStatus.statistics.sleeps && queueParentStatus.directory != queueChildStatus.directory &&
        queueParentStatus.directory != secondChildStatus.directory && runtime.Reap() == 1 &&
        !events.Statistics().handles && !events.Statistics().objects && !store.OpenCount() &&
        !files.Statistics().reclaimFailures &&
        frames.getStatistics().freeFrames == baseline, "launch broker returns the actual child and channel");

    // Keep stopped slots occupied during admission so the second waiter uses
    // the first slot in the upper bitmap word. The fillers never execute.
    constexpr uint32_t upperSlot = 32, eventOwner = 91;
    uint32_t firstWaiter, upperWaiter, firstEvent, upperEvent, controlEvent;
    {
        InterruptGuard guard;
        const int created = events.CreateForOwner(eventOwner, 0, GTOS_EVENT_RIGHT_ALL);
        Require(created > 0, "create an auto-reset event");
        controlEvent = static_cast<uint32_t>(created);
        const auto admitWaiter = [&](uint32_t nextOwner, uint32_t& handle) {
            const int duplicate = events.DuplicateForOwner(eventOwner, controlEvent, nextOwner, GTOS_EVENT_RIGHT_WAIT);
            Require(duplicate > 0, "duplicate the same event for a separate owner");
            handle = static_cast<uint32_t>(duplicate);
            Require(PairEnvironment(environment, handle, controlEvent), "event waiter environment");
            const uint32_t id = admit(8, &environment);
            Require(id == nextOwner, "event assigned to the admitting owner");
            return id;
        };
        firstWaiter = admitWaiter(queue.result.id + 1, firstEvent);
        for (uint32_t filler = 1; filler < upperSlot; ++filler)
            Require(runtime.RequestExit(admit(0), 0), "occupy an intermediate slot without a waiter");
        upperWaiter = admitWaiter(firstWaiter + upperSlot, upperEvent);
    }
    NativeRuntime::SlotObservation lowWait = {}, highWait = {};
    Require(runtime.ObserveSlot(firstWaiter, lowWait) && lowWait.index == 0 &&
        runtime.ObserveSlot(upperWaiter, highWait) && highWait.index == upperSlot,
        "actual waiters straddle the index word boundary");
    WaitReady(runtime, tasks, firstWaiter);
    WaitReady(runtime, tasks, upperWaiter);
    WaitTicks(tasks, 2);
    NativeStatus lowStatus = {}, highStatus = {};
    Require(runtime.Status(firstWaiter, lowStatus) && lowStatus.statistics.sleeps == 1 &&
        runtime.Status(upperWaiter, highStatus) && highStatus.statistics.sleeps == 1 &&
        events.Set(eventOwner, controlEvent) == 0, "both waiters block before the first signal");
    WaitReady(runtime, tasks, firstWaiter, 4);
    WaitTicks(tasks, 2);
    Require(runtime.Status(upperWaiter, highStatus) && highStatus.live && highStatus.statistics.sleeps == 1,
        "one auto-reset signal cannot wake both waiters");
    Require(events.Close(firstWaiter, firstEvent) == 0, "close wakes the low-slot waiter");
    CheckConnectedExit(runtime, tasks, firstWaiter, 8, 1);
    Require(events.Set(eventOwner, controlEvent) == 0, "second signal reaches the high-slot waiter");
    WaitReady(runtime, tasks, upperWaiter, 4);
    WaitTicks(tasks, 2);
    Require(events.Close(upperWaiter, upperEvent) == 0 && events.Close(eventOwner, controlEvent) == 0,
        "close wakes the high-slot waiter");
    CheckConnectedExit(runtime, tasks, upperWaiter, 8, 1);
    const uint32_t waiters[] = {firstWaiter, upperWaiter};
    for (const uint32_t id : waiters) {
        gtos_perfetto_probe::Record proof = {};
        Require(runtime.ReadMemory(id, gtos_perfetto_probe::RecordAddress, &proof, sizeof(proof)) &&
            proof.base == 0 && proof.fault_address == static_cast<uint32_t>(GTOS_EVENT_ERR_BAD_HANDLE),
            "each waiter reads its own signal and close status");
    }
    Require(runtime.Reap() == upperSlot + 1 && !events.Statistics().handles &&
        !events.Statistics().objects && frames.getStatistics().freeFrames == baseline,
        "event waiters and intermediate slots fully reclaimed");
    printf((char*)"CONTENT EVENT WAITERS PASS slots=0,32 signal=2 close=2 reaped=33\n");

    CheckBorrowedImage(runtime, tasks, frames, events, upperWaiter + 1, moduleSource(8));
    CheckPairCapacity(loopback, NativeLoopback::MaximumSockets);
    static NativeLoopback::BrowserStorage browserStorage;
    NativeLoopback browserLoopback;
    Require(!loopback.EnableBrowserProfile(browserStorage), "used socket pool cannot be replaced");
    Require(browserLoopback.EnableBrowserProfile(browserStorage) &&
        !browserLoopback.EnableBrowserProfile(browserStorage), "browser pool installed once");
    CheckPairCapacity(browserLoopback, NativeLoopback::BrowserMaximumSockets);
    printf((char*)"CONTENT LOOPBACK CAPACITY PASS legacy=16 browser=256\n");
    printf((char*)"CONTENT CHILD BROKER PASS requests=2 user_checks=81 reaped=3 events=0\n");
    printf((char*)"CONTENT RENDERER POLICY PASS private_stream=1 assets=1 font_read=1 profile_denied=1 exit_reap=1\n");
    printf((char*)"CONTENT CONNECTED CHILD PASS file_close=1 stale_parent=1 rollback=1 reaped=2\n");
    printf((char*)"CONTENT DIRECT STREAM PASS parent_checks=20 child_checks=14 reaped=2\n");
    printf((char*)"CONTENT LOOPBACK PAIR PASS checks=37 last=4096 wrapped=103\n");
    printf((char*)"CONTENT LOOPBACK FILE PASS moved=2 dropped=1 handles=0\n");
    printf((char*)"CONTENT LOOPBACK OWNER PASS free=");
    printfHex32(frames.getStatistics().freeFrames);
    printf((char*)" expected=");
    printfHex32(baseline);
    printf((char*)"\n");
    Finish(true);
}
