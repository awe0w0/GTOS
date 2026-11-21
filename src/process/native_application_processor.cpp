#include <process/native_runtime.h>
#include <hardwarecommunication/cpu_work_pool.h>
#include <memory/criticalsection.h>

using namespace gtos;
using namespace gtos::hardwarecommunication;
using namespace gtos::process;

bool NativeRuntime::EnableApplicationProcessor(CpuWorkPool& pool, uint32_t apicId) {
    memory::InterruptGuard guard;
    if (!SafeKernelContext() || !threadsEnabled || !fp.Enabled() || !pool.Started()
        || scheduler->dispatchApplication || apicId >= 255) return false;
    bool admitted = false;
    for (uint32_t i = 0; i < slotCount; ++i)
        if (slots[i].occupied && slots[i].status.live && slots[i].process->content)
            admitted = true;
    if (!admitted) return false;
    CpuWorkerSnapshot worker;
    bool ready = false;
    for (uint32_t i = 0; pool.GetWorker(i, worker); ++i)
        if (worker.apicId == apicId && worker.state == CpuWorkerIdle) ready = true;
    if (!ready) return false;
    applicationProcessor.pool = &pool;
    applicationProcessor.apicId = apicId;
    applicationProcessor.recall = &RecallApplicationProcessor;
    scheduler->applicationDispatcher = this;
    scheduler->dispatchApplication = &ScheduleApplicationProcessor;
    for (uint32_t i = 0; i < slotCount; ++i)
        if (slots[i].occupied && slots[i].status.live && slots[i].process->content)
            scheduler->SetAffinity(&slots[i].task, 3);
    return true;
}

bool NativeRuntime::CollectApplicationProcessor() {
    ApplicationProcessorState& ap = applicationProcessor;
    Slot& thread = *ap.running;
    Task* local = scheduler->CurrentTask();
    if (local && local->userMode && local->directoryAddress != thread.task.directoryAddress)
        return false;
    CpuWorkUserResult result;
    const CpuWorkCollectStatus status = ap.pool->CollectUser(ap.apicId, result);
    if (status == CpuWorkPending || status == CpuWorkTicketInvalid) return false;
    ap.running = 0;
    ap.interruptRequested = false;
    const bool timer = ap.timerInterrupt;
    ap.timerInterrupt = false;
    if (thread.task.state == TaskTerminated || !thread.status.live) return true;
    if (status == CpuWorkFailed) {
        ++ap.statistics.failures;
        ap.limited = true;
        thread.task.state = TaskReady;
        return true;
    }
    if (result.directory != thread.task.directoryAddress || result.frame.cs != 0x23
        || thread.task.state != TaskOnApplicationProcessor || !fp.Import(thread.fp, result.fpImage))
        fp.Panic("application processor result");
    if (result.enteredUser) ++ap.statistics.entered;
    *thread.task.cpustate = result.frame;
    if (result.frame.vector == 0xF1) {
        if (result.enteredUser) {
            ++ap.statistics.preemptions;
            if (timer) {
                ++thread.task.statistics.runTicks;
                scheduler->AccountUserTick(thread.task);
            }
        }
        thread.task.state = TaskReady;
    } else {
        ap.faultAddress = result.faultAddress;
        ap.pending = &thread;
    }
    return true;
}

bool NativeRuntime::RecallApplicationProcessor(NativeRuntime& runtime, Slot&) {
    ApplicationProcessorState& ap = runtime.applicationProcessor;
    if (runtime.CollectApplicationProcessor()) return true;
    ++ap.statistics.recalls;
    if (!ap.interruptRequested) ap.interruptRequested = ap.pool->InterruptUser(ap.apicId);
    for (uint32_t poll = 0; poll < 4000000U; ++poll) {
        if (runtime.CollectApplicationProcessor()) return true;
        asm volatile("pause");
    }
    // Keep the lease on a lost worker. A map operation or group reap may
    // proceed only after the pool confirms the AP is out of the directory.
    ++ap.statistics.failures;
    ap.limited = true;
    ap.interruptRequested = false;
    return false;
}

CPUState* NativeRuntime::ScheduleApplicationProcessor(NativeRuntime& runtime, bool timer) {
    ApplicationProcessorState& ap = runtime.applicationProcessor;
    TaskManager& scheduler = *runtime.scheduler;
    if (ap.relaying) return 0;
    if (ap.running && !runtime.CollectApplicationProcessor()) {
        if (timer && !ap.interruptRequested) {
            ap.interruptRequested = ap.pool->InterruptUser(ap.apicId);
            ap.timerInterrupt = ap.interruptRequested;
        }
        return 0;
    }
    if (ap.pending) {
        Slot& thread = *ap.pending;
        ap.pending = 0;
        const int slot = scheduler.IndexOf(&thread.task);
        if (slot < 0 || !thread.status.live || thread.task.state != TaskOnApplicationProcessor)
            runtime.fp.Panic("application processor trap owner");
        CPUState* frame = scheduler.DispatchReady(slot);
        ap.relaying = true;
        CPUState* next;
        if (frame->vector == 0x80) {
            ++ap.statistics.systemCalls;
            next = runtime.HandleSyscall(frame);
        } else {
            ++ap.statistics.faults;
            next = runtime.HandleFault(frame, ap.faultAddress);
        }
        ap.relaying = false;
        if (!next) runtime.fp.Panic("application processor trap dispatch");
        return next;
    }
    if (ap.limited) return 0;

    // Leave the first runnable content thread for the BSP. The next
    // sibling can execute in parallel with it or with the desktop.
    const int start = scheduler.currentTask < 0 ? 0 : scheduler.currentTask + 1;
    Slot* local = 0;
    for (int offset = 0; offset < scheduler.numTasks; ++offset) {
        const int index = (start + offset) % scheduler.numTasks;
        Task& task = *scheduler.tasks[index];
        if (task.state != TaskReady || !task.userMode || !(task.affinityMask & 2)
            || task.nativeSlot >= runtime.slotCount) continue;
        Slot& thread = runtime.slots[task.nativeSlot];
        if (!thread.status.live || &thread.task != &task || !thread.process->content) continue;
        if (!local) { local = &thread; continue; }
        if (thread.process != local->process) continue;
        Task* previous = scheduler.CurrentTask();
        if (previous && previous->userMode && previous->directoryAddress != task.directoryAddress) return 0;

        const CpuWorkUserRequest request {*task.cpustate, thread.process->status.id,
            thread.status.id, task.nativeSlot, NativeFpSse2, &thread.fp.image};
        const CpuWorkSubmitStatus submitted = ap.pool->SubmitUser(ap.apicId, thread.Space(), request);
        if (submitted == CpuWorkAccepted || submitted == CpuWorkAcceptedWakeFailed) {
            thread.task.state = TaskOnApplicationProcessor;
            ++thread.task.statistics.dispatches;
            ap.running = &thread;
            if (submitted == CpuWorkAcceptedWakeFailed) {
                ++ap.statistics.failures;
                ap.limited = true;
            }
        }
        break;
    }
    return 0;
}
