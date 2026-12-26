#include <process/native_runtime.h>
#include <process/event_abi.h>
#include <process/loopback_abi.h>
#include <hardwarecommunication/cpu_work_pool.h>
#include <memory/criticalsection.h>

using namespace gtos;
using namespace gtos::hardwarecommunication;
using namespace gtos::process;

namespace {
    // Use the actual BSP root. After the first cross-root lease, grant the
    // remaining leases under the kernel root and restore CR3 at dispatch exit.
    class WorkerAddressSpace {
        const uint32_t kernel;
        uint32_t previous;
    public:
        explicit WorkerAddressSpace(uint32_t kernel) : kernel(kernel), previous(0) {}
        void Prepare(uint32_t target) {
            if (previous) return;
            uint32_t current;
            asm volatile("mov %%cr3,%0" : "=r"(current) : : "memory");
            if (current == kernel || current == target) return;
            previous = current;
            asm volatile("mov %0,%%cr3" : : "r"(kernel) : "memory");
        }
        ~WorkerAddressSpace() {
            if (previous) asm volatile("mov %0,%%cr3" :: "r"(previous) : "memory");
        }
        WorkerAddressSpace(const WorkerAddressSpace&) = delete;
        WorkerAddressSpace& operator=(const WorkerAddressSpace&) = delete;
    };
}

uint32_t NativeRuntime::EnableApplicationProcessors(CpuWorkPool& pool, uint32_t maximum) {
    memory::InterruptGuard guard;
    if (!SafeKernelContext() || !threadsEnabled || !fp.Enabled() || !pool.Started()
        || scheduler->dispatchApplication || !maximum || maximum > MaximumApplicationProcessors) return 0;
    bool admitted = false;
    for (uint32_t i = 0; i < slotCount; ++i)
        if (slots[i].occupied && slots[i].status.live && slots[i].process->content)
            admitted = true;
    if (!admitted) return 0;

    ApplicationProcessorState& ap = applicationProcessor;
    CpuWorkerSnapshot worker;
    for (uint32_t i = 0; ap.count < maximum && pool.GetWorker(i, worker); ++i) {
        if (worker.state == CpuWorkerIdle) {
            ap.statistics.processors[ap.count].apicId = worker.apicId;
            ap.lanes[ap.count++].apicId = worker.apicId;
        }
    }
    if (!ap.count) return 0;
    ap.statistics.processorCount = ap.count;
    ap.pool = &pool;
    ap.recall = &RecallApplicationProcessor;
    scheduler->applicationDispatcher = this;
    scheduler->dispatchApplication = &ScheduleApplicationProcessor;
    // A trapped thread stays off the ready list until the BSP handles
    // the trap. Check once before HLT without spinning on running users.
    scheduler->applicationReturnReady = [](NativeRuntime& runtime) {
        ApplicationProcessorState& ap = runtime.applicationProcessor;
        for (uint32_t i = 0; i < ap.count; ++i) {
            const ApplicationProcessorLane& lane = ap.lanes[i];
            if (lane.pending || (lane.running && !lane.limited && ap.pool->UserResultReady(lane.apicId))) {
                ++ap.statistics.idleReturns;
                return true;
            }
        }
        return false;
    };
    scheduler->applicationProcessorCount = ap.count;
    const uint32_t affinity = (1U << scheduler->OnlineProcessors()) - 1;
    for (uint32_t i = 0; i < slotCount; ++i)
        if (slots[i].occupied && slots[i].status.live && slots[i].process->content)
            scheduler->SetAffinity(&slots[i].task, affinity);
    return ap.count;
}

bool NativeRuntime::CollectApplicationProcessor(uint32_t index) {
    ApplicationProcessorState& ap = applicationProcessor;
    ApplicationProcessorLane& lane = ap.lanes[index];
    Slot& thread = *lane.running;
    Task* local = scheduler->CurrentTask();
    CpuWorkUserResult result;
    const bool otherProcess = local && local->userMode &&
        local->directoryAddress != thread.task.directoryAddress;
    const CpuWorkCollectStatus status = ap.pool->CollectUser(lane.apicId, result, otherProcess);
    if (status == CpuWorkPending) return false;
    if (status == CpuWorkTicketInvalid) {
        if (!lane.limited) ++ap.statistics.failures;
        lane.limited = true;
        return false;
    }
    lane.running = 0;
    lane.interruptRequested = false;
    const bool timer = lane.timerInterrupt;
    lane.timerInterrupt = false;
    if (thread.task.state == TaskTerminated || !thread.status.live) return true;
    if (status == CpuWorkFailed) {
        ++ap.statistics.failures;
        lane.limited = true;
        scheduler->SetTaskState(thread.task, TaskReady);
        return true;
    }
    if (result.directory != thread.task.directoryAddress || result.frame.cs != 0x23
        || thread.task.state != TaskOnApplicationProcessor || !fp.Import(thread.fp, result.fpImage))
        fp.Panic("application processor result");
    if (result.enteredUser) {
        ++ap.statistics.entered;
        ++ap.statistics.processors[index].entered;
        ap.statistics.executedCpuMask |= 1U << (index + 1);
    }
    *thread.task.cpustate = result.frame;
    if (result.frame.vector == 0xF1) {
        if (result.enteredUser) {
            ++ap.statistics.preemptions;
            if (timer) {
                ++thread.task.statistics.runTicks;
                scheduler->AccountUserTick(thread.task);
            }
        }
        scheduler->SetTaskState(thread.task, TaskReady);
    } else {
        lane.faultAddress = result.faultAddress;
        lane.pending = &thread;
    }
    return true;
}

bool NativeRuntime::RecallApplicationProcessor(NativeRuntime& runtime, Slot& process) {
    ApplicationProcessorState& ap = runtime.applicationProcessor;
    bool waiting = false;
    // Request every stop before polling. A layout mutation cannot start
    // until every worker using this process has returned its lease.
    for (uint32_t i = 0; i < ap.count; ++i) {
        ApplicationProcessorLane& lane = ap.lanes[i];
        if (!lane.running || lane.running->process != &process || runtime.CollectApplicationProcessor(i)) continue;
        ++ap.statistics.recalls;
        if (!lane.interruptRequested) lane.interruptRequested = ap.pool->InterruptUser(lane.apicId);
        waiting = true;
    }
    if (!waiting) return true;
    for (uint32_t poll = 0; poll < 4000000U; ++poll) {
        waiting = false;
        for (uint32_t i = 0; i < ap.count; ++i) {
            ApplicationProcessorLane& lane = ap.lanes[i];
            if (lane.running && lane.running->process == &process && !runtime.CollectApplicationProcessor(i))
                waiting = true;
        }
        if (!waiting) return true;
        asm volatile("pause");
    }
    for (uint32_t i = 0; i < ap.count; ++i) {
        ApplicationProcessorLane& lane = ap.lanes[i];
        if (lane.running && lane.running->process == &process) {
            ++ap.statistics.failures;
            lane.limited = true;
            lane.interruptRequested = false;
        }
    }
    return false; // Retain live leases until there is positive stop evidence.
}

CPUState* NativeRuntime::ScheduleApplicationProcessor(NativeRuntime& runtime, bool timer) {
    ApplicationProcessorState& ap = runtime.applicationProcessor;
    TaskManager& scheduler = *runtime.scheduler;
    if (ap.relaying) return 0;
    uint32_t idle = 0;
    for (uint32_t i = 0; i < ap.count; ++i) {
        ApplicationProcessorLane& lane = ap.lanes[i];
        if (lane.running && !runtime.CollectApplicationProcessor(i) && timer && !lane.interruptRequested) {
            lane.interruptRequested = ap.pool->InterruptUser(lane.apicId);
            lane.timerInterrupt = lane.interruptRequested;
        }
        if (!lane.running && !lane.pending && !lane.limited) idle |= 1U << (i + 1);
    }
    // After a synchronous return, service at most one more IPC or event
    // request in round-robin order. Leave faults and heavier work for a new turn.
    const uint32_t first = ap.nextReturn;
    const Task* relayed[2] = {};
    unsigned completed = 0;
    for (uint32_t offset = 0; offset < ap.count; ++offset) {
        const uint32_t index = (first + offset) % ap.count;
        ApplicationProcessorLane& lane = ap.lanes[index];
        if (!lane.pending) continue;
        Slot& thread = *lane.pending;
        const int slot = scheduler.IndexOf(&thread.task);
        if (slot < 0 || !thread.status.live || thread.task.state != TaskOnApplicationProcessor)
            runtime.fp.Panic("application processor trap owner");
        if (completed) {
            const CPUState& trap = *thread.task.cpustate;
            const bool event = trap.eax >= GTOS_SYS_EVENT_CREATE && trap.eax <= GTOS_SYS_EVENT_WAIT;
            const bool ipc = trap.eax >= GTOS_SYS_LOOPBACK_OPEN && trap.eax <= GTOS_SYS_LOOPBACK_PAIR;
            if (trap.vector != 0x80 || (!event && !ipc)) break;
        }
        lane.pending = 0;
        ap.nextReturn = (index + 1) % ap.count;
        Task* const interrupted = scheduler.CurrentTask();
        CPUState* frame = scheduler.DispatchReady(slot);
        const bool syscall = frame->vector == 0x80;
        ap.relaying = true;
        CPUState* next;
        if (syscall) {
            ++ap.statistics.systemCalls;
            next = runtime.HandleSyscall(frame);
        } else {
            ++ap.statistics.faults;
            next = runtime.HandleFault(frame, lane.faultAddress);
        }
        ap.relaying = false;
        if (!next) runtime.fp.Panic("application processor trap dispatch");
        if (syscall && next == frame && scheduler.CurrentTask() == &thread.task
            && thread.task.state == TaskRunning) {
            // The AP's syscall is complete. Let the regular BSP rotation pick
            // who runs next. A join can move or remove the interrupted task.
            const int interruptedSlot = interrupted ? scheduler.IndexOf(interrupted) : -1;
            if (!interrupted || interruptedSlot >= 0) {
                scheduler.SetTaskState(thread.task, TaskReady);
                scheduler.currentTask = interruptedSlot;
                relayed[completed++] = &thread.task;
                if (completed == 2) break;
                continue;
            }
        }
        return next;
    }

    if (completed) {
        // Syscalls can recall other workers. Recompute idle lanes once.
        idle = 0;
        for (uint32_t i = 0; i < ap.count; ++i) {
            const ApplicationProcessorLane& spare = ap.lanes[i];
            if (!spare.running && !spare.pending && !spare.limited) idle |= 1U << (i + 1);
        }
    }
    if (!idle) return 0;
    // Leave a runnable thread on the BSP. The first AP normally receives
    // recently syscall-active threads. When it is occupied, another process
    // with no active worker may use one of the remaining lanes.
    const int begin = scheduler.currentTask + 1;
    int end = scheduler.numTasks;
    bool wrapped = false;
    bool reservedForBootstrap = false;
    WorkerAddressSpace root(scheduler.kernelDirectory);
    for (int slot = scheduler.FirstReady(begin, end); idle;
         slot = scheduler.FirstReady(slot + 1, end)) {
        if (slot < 0) {
            if (wrapped) break;
            wrapped = true;
            end = begin;
            slot = scheduler.FirstReady(0, end);
            if (slot < 0) break;
        }
        Task& task = *scheduler.tasks[slot];
        if (task.state != TaskReady || !task.userMode || !(task.affinityMask & ~1U)
            || task.nativeSlot >= runtime.slotCount) continue;
        Slot& thread = runtime.slots[task.nativeSlot];
        if (!thread.status.live || &thread.task != &task || !thread.process->content) continue;
        if (!reservedForBootstrap && (task.affinityMask & 1U)) {
            reservedForBootstrap = true;
            continue;
        }
        if (&task == relayed[0] || &task == relayed[1]) continue;
        uint32_t eligible = idle & task.affinityMask;
        if (task.statistics.runTicks - thread.syscallRunTick < 2) {
            const Slot* primary = ap.lanes[0].running;
            bool independent = primary && primary->process != thread.process;
            for (uint32_t i = 1; independent && i < ap.count; ++i) {
                const Slot* running = ap.lanes[i].running;
                if (running && running->process == thread.process) independent = false;
            }
            if (!independent) eligible &= 2U;
        }
        if (!eligible) continue;
        const uint32_t index = __builtin_ctz(eligible) - 1;
        ApplicationProcessorLane& lane = ap.lanes[index];
        const CpuWorkUserRequest request {*task.cpustate, thread.process->status.id,
            thread.status.id, task.nativeUserSlot, NativeFpSse2, &thread.fp.image};
        root.Prepare(task.directoryAddress);
        const CpuWorkSubmitStatus submitted = ap.pool->SubmitUser(lane.apicId, thread.Space(), request);
        if (submitted == CpuWorkAccepted || submitted == CpuWorkAcceptedWakeFailed) {
            scheduler.SetTaskState(task, TaskOnApplicationProcessor);
            ++task.statistics.dispatches;
            lane.running = &thread;
            idle &= ~(1U << (index + 1));
            if (submitted == CpuWorkAcceptedWakeFailed) {
                ++ap.statistics.failures;
                lane.limited = true;
            }
        }
    }
    return 0;
}
