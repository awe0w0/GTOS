#include <multitasking.h>

using namespace gtos;

namespace {
    uint32_t DisableInterrupts() {
#ifdef GTOS_CPU_TEST
        return 0x202;
#else
        uint32_t flags;
        asm volatile("pushfl; popl %0; cli" : "=r"(flags) : : "memory");
        return flags;
#endif
    }
    void RestoreInterrupts(uint32_t flags) {
#ifndef GTOS_CPU_TEST
        // Restore only IF; do not expose compiler arithmetic flags to popfl.
        if (flags & 0x200) asm volatile("sti" : : : "memory");
#else
        (void)flags;
#endif
    }
    void WaitForInterrupt() {
#ifndef GTOS_CPU_TEST
        // STI's interrupt shadow closes the interrupt-before-HLT race.
        asm volatile("sti; hlt; cli" : : : "memory");
#endif
    }
    class InterruptGuard {
        uint32_t flags;
    public:
        InterruptGuard() : flags(DisableInterrupts()) {}
        ~InterruptGuard() { RestoreInterrupts(flags); }
    };
    bool ClockBootstrapProcessor() {
#ifdef GTOS_CPU_TEST
        return true;
#else
        uint32_t before, after;
        asm volatile("pushfl; popl %0; movl %0,%1; xorl $0x200000,%1;"
                     "pushl %1; popfl; pushfl; popl %1; pushl %0; popfl"
                     : "=&r"(before), "=&r"(after) : : "cc", "memory");
        if (!((before ^ after) & 0x200000)) return false;
        uint32_t a, b, c, d;
        asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0));
        if (a < 1) return false;
        asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
        if ((d & 0x220) != 0x220) return false; // APIC/MSR permit BSP identity.
        asm volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(0x1B));
        return (a & 0x100) != 0;
#endif
    }
    void SelfTestEntry() {}
}

void Task::Initialize(uint16_t codeSelector, void (*entry)()) {
    // The frame plus 12 padding bytes yields ESP % 16 == 12 on entry to
    // Bootstrap. Ring-0 IRET consumes the frame except its final esp/ss slots.
    cpustate = (CPUState*)(stack + sizeof(stack) - sizeof(CPUState) - 12);
    cpustate->ds = cpustate->es = cpustate->fs = cpustate->gs = 0x18;
    userMode = false; directoryAddress = kernelStackTop = 0;
    nativeSlot = nativeUserSlot = ~0U; nativeId = 0;
    cpustate->eax = cpustate->ebx = cpustate->ecx = cpustate->edx = 0;
    cpustate->esi = cpustate->edi = cpustate->ebp = 0;
    cpustate->vector = cpustate->error = 0;
    cpustate->eip = (uint32_t)&Task::Bootstrap;
    cpustate->cs = codeSelector;
    cpustate->eflags = 0x202;
    cpustate->esp = 0; // Bootstrap is noreturn; synthetic return address.
    cpustate->ss = (uint32_t)this; // First cdecl argument to Bootstrap.
    entrypoint = entry;
    owner = 0;
    schedulerSlot = -1;
    state = TaskNew;
    wakeTick = 0;
    affinityMask = 1;
    statistics.runTicks = statistics.dispatches = 0;
    statistics.yields = statistics.sleeps = 0;
    cpuClock.Reset(); processCpuClock.Reset(); cpuProcess = this;
}

Task::Task(GlobalDescriptorTable* gdt, void entry()) {
    Initialize(gdt ? gdt->CodeSegmentSelector() : 0, entry);
}
Task::Task(uint16_t codeSelector, void entry()) { Initialize(codeSelector, entry); }
Task::~Task() {
    // Lifetime is caller-owned: remove a non-running task before destroying it.
}
void Task::Bootstrap(Task* task) {
    task->entrypoint();
    task->owner->ExitCurrent();
}
TaskState Task::State() const { return state; }
TaskStatistics Task::Statistics() const { InterruptGuard guard; return statistics; }
uint32_t Task::AffinityMask() const { return affinityMask; }
bool Task::UserMode() const { return userMode; }

TaskManager::TaskManager() : readySlots{}, numTasks(0), currentTask(-1), bootContext(0),
    ticks(0), clock(), clockPage(0), bootTicks(0), switches(0), nativeGdt(0), kernelDirectory(0), kernelCr0(0),
    nativeFpEnabled(false), applicationDispatcher(0), dispatchApplication(0), applicationReturnReady(0),
    applicationProcessorCount(0) {
    for (int i = 0; i < MaxTaskCount; ++i) tasks[i] = 0;
}
TaskManager::~TaskManager() {}
int TaskManager::IndexOf(Task* task) const {
    if (!task || task->owner != this) return -1;
    const int slot = task->schedulerSlot;
    return slot >= 0 && slot < numTasks && tasks[slot] == task ? slot : -1;
}
int TaskManager::FirstReady(int begin, int end) const {
    if (begin >= end) return -1;
    int word = begin / 32;
    const int last = (end - 1) / 32;
    uint32_t bits = readySlots[word] & (~0U << (begin % 32));
    for (;;) {
        if (bits) {
            const int slot = word * 32 + __builtin_ctz(bits);
            return slot < end ? slot : -1;
        }
        if (++word > last) return -1;
        bits = readySlots[word];
    }
}
bool TaskManager::AddTask(Task* task) {
    InterruptGuard guard;
    if (!task || numTasks == MaxTaskCount || task->owner || task->state != TaskNew
        || (!task->entrypoint && !task->userMode) || !task->cpustate->cs) return false;
    task->schedulerSlot = numTasks;
    tasks[numTasks++] = task;
    task->owner = this;
    SetTaskState(*task, TaskReady);
    return true;
}
bool TaskManager::RemoveTask(Task* task) {
    InterruptGuard guard;
    int index = IndexOf(task);
    if (index < 0 || index == currentTask || task->state == TaskOnApplicationProcessor) return false;
    for (int i = index; i + 1 < numTasks; ++i) {
        tasks[i] = tasks[i + 1];
        tasks[i]->schedulerSlot = i;
        SetReadySlot(i, tasks[i]->state == TaskReady);
    }
    SetReadySlot(numTasks - 1, false);
    tasks[--numTasks] = 0;
    if (currentTask > index) --currentTask;
    task->owner = 0;
    task->schedulerSlot = -1;
    task->state = TaskTerminated;
    return true;
}
bool TaskManager::TerminateTask(Task* task) {
    InterruptGuard guard;
    if (IndexOf(task) < 0 || task->state == TaskTerminated) return false;
    SetTaskState(*task, TaskTerminated);
    return true;
}
bool TaskManager::SleepTask(Task* task, uint32_t durationTicks) {
    InterruptGuard guard;
    // Half-range bound makes deadline comparisons safe across tick rollover.
    if (IndexOf(task) < 0 || !durationTicks || durationTicks > 0x7FFFFFFFU
        || (task->state != TaskReady && task->state != TaskRunning)) return false;
    task->wakeTick = ticks + durationTicks;
    SetTaskState(*task, TaskSleeping);
    ++task->statistics.sleeps;
    return true;
}
bool TaskManager::WakeTask(Task* task) {
    InterruptGuard guard;
    if (IndexOf(task) < 0 || task->state != TaskSleeping) return false;
    SetTaskState(*task, TaskReady);
    return true;
}
bool TaskManager::SetAffinity(Task* task, uint32_t cpuMask) {
    InterruptGuard guard;
    const uint32_t supported = (1U << OnlineProcessors()) - 1;
    if (IndexOf(task) < 0 || task->state == TaskTerminated || task->state == TaskOnApplicationProcessor
        || !(cpuMask & 1) || (cpuMask & ~supported) || (cpuMask != 1 && !task->userMode)) return false;
    task->affinityMask = cpuMask;
    return true;
}
bool TaskManager::SleepCurrent(uint32_t durationTicks) {
    if (!durationTicks) return YieldCurrent();
    uint32_t flags = DisableInterrupts();
    Task* task = CurrentTask();
    if (!(flags & 0x200) || !task || !SleepTask(task, durationTicks)) {
        RestoreInterrupts(flags);
        return false;
    }
    while (task->state == TaskSleeping) WaitForInterrupt();
    RestoreInterrupts(flags);
    return true;
}
bool TaskManager::YieldCurrent() {
    uint32_t flags = DisableInterrupts();
    Task* task = CurrentTask();
    if (!(flags & 0x200)) { RestoreInterrupts(flags); return false; }
    uint32_t before = task ? task->statistics.dispatches : ticks;
    if (task) ++task->statistics.yields;
    do { WaitForInterrupt(); }
    while (task ? task->statistics.dispatches == before : ticks == before);
    RestoreInterrupts(flags);
    return true;
}
void TaskManager::ExitCurrent() {
    DisableInterrupts();
    Task* task = CurrentTask();
    if (task) SetTaskState(*task, TaskTerminated);
    for (;;) WaitForInterrupt();
}

CPUState* TaskManager::Schedule(CPUState* cpustate) { return Dispatch(cpustate, true); }
CPUState* TaskManager::Reschedule(CPUState* cpustate) { return Dispatch(cpustate, false); }
bool TaskManager::BootHasReadyTask() const {
    if (currentTask >= 0) return false;
    if (FirstReady(0, numTasks) >= 0) return true;
    return applicationReturnReady && applicationReturnReady(*applicationDispatcher);
}
CPUState* TaskManager::SelectContext(Task* task, CPUState* frame) {
#ifndef GTOS_CPU_TEST
    if (nativeGdt) {
        const bool user = task && task->userMode;
        const uint32_t directory = user ? task->directoryAddress : kernelDirectory;
        if (user) {
            nativeGdt->SetKernelStack(task->kernelStackTop);
            nativeGdt->SetUserIdentity(task->cpuProcess->nativeId, task->nativeId, task->nativeUserSlot);
            // Return only arithmetic flags + DF, with IF forced on. Users
            // cannot carry NT/VM/IOPL/AC or reserved flags into a resumed frame.
            frame->eflags = (frame->eflags & 0xCD5U) | 0x202U;
        } else nativeGdt->SetUserIdentity(0, 0, 0);
        uint32_t current; asm volatile("mov %%cr3,%0" : "=r"(current));
        if (current != directory) asm volatile("mov %0,%%cr3" : : "r"(directory) : "memory");
        // Enabled ownership keeps TS guarded throughout C++ and restores only
        // in the final assembly epilogue. Preserve the old disabled policy.
        if (!nativeFpEnabled) {
            const uint32_t cr0 = user ? (kernelCr0 | 0xAU) : kernelCr0;
            asm volatile("mov %0,%%cr0" : : "r"(cr0) : "memory");
        }
    }
#else
    (void)task;
#endif
    return frame;
}
CPUState* TaskManager::DispatchReady(int slot) {
    Task& task = *tasks[slot];
    if (currentTask != slot) ++switches;
    currentTask = slot;
    SetTaskState(task, TaskRunning);
    ++task.statistics.dispatches;
    return SelectContext(&task, task.cpustate);
}
void TaskManager::AccountUserTick(Task& task) {
    task.cpuClock.Advance();
    task.cpuProcess->processCpuClock.Advance();
}
void TaskManager::SetClockPage(GtosClockPage* page) {
    clockPage = page;
    if (page) clock.Publish(*page);
}
CPUState* TaskManager::Dispatch(CPUState* cpustate, bool timer) {
    // Called with IF clear on BSP. Only real PIT dispatch advances time.
    if (!cpustate) return cpustate;
    if (timer) {
        ++ticks;
        clock.Advance();
        if (clockPage) clock.Publish(*clockPage);
    }
    int previous = currentTask;
    if (currentTask >= 0) {
        Task* task = tasks[currentTask];
        task->cpustate = cpustate;
        if (timer) ++task->statistics.runTicks;
        if (timer && task->userMode && task->state == TaskRunning) AccountUserTick(*task);
        if (task->state == TaskRunning) SetTaskState(*task, TaskReady);
    } else {
        bootContext = cpustate;
        if (timer) ++bootTicks;
    }
    if (timer) {
        for (int i = 0; i < numTasks; ++i) {
            if (tasks[i]->state == TaskSleeping
                && (int32_t)(ticks - tasks[i]->wakeTick) >= 0)
                SetTaskState(*tasks[i], TaskReady);
        }
    }
    if (dispatchApplication) {
        CPUState* next = dispatchApplication(*applicationDispatcher, timer);
        if (next) return next;
    }
    // Every task allows the BSP. The always-runnable boot slot follows the
    // last task in the round robin, before wrapping to slot zero.
    const int slot = FirstReady(currentTask + 1, numTasks);
    if (slot >= 0) return DispatchReady(slot);
    currentTask = -1;
    if (previous != currentTask) ++switches;
    return SelectContext(0, bootContext);
}
uint32_t TaskManager::Ticks() const { return ticks; }
int TaskManager::ReadClock(GtosClockReadResult& result) const {
    InterruptGuard guard;
    if (!ClockBootstrapProcessor()) return GTOS_CLOCK_ERR_BAD_STATE;
    return clock.Read(result);
}
int TaskManager::ReadCpuClock(uint32_t scope, GtosCpuClockReadResult& result) const {
    InterruptGuard guard;
    if (scope != GTOS_CPU_CLOCK_THREAD && scope != GTOS_CPU_CLOCK_PROCESS)
        return GTOS_CPU_CLOCK_ERR_UNSUPPORTED;
    Task* task = CurrentTask();
    if (!ClockBootstrapProcessor() || !task || !task->userMode || task->state != TaskRunning
        || task->owner != this || !task->cpuProcess->userMode || task->cpuProcess->owner != this)
        return GTOS_CPU_CLOCK_ERR_BAD_STATE;
    return scope == GTOS_CPU_CLOCK_THREAD ? task->cpuClock.Read(scope, result)
        : task->cpuProcess->processCpuClock.Read(scope, result);
}
uint32_t TaskManager::BootTicks() const { return bootTicks; }
uint32_t TaskManager::ContextSwitches() const { return switches; }
int TaskManager::TaskCount() const { return numTasks; }
Task* TaskManager::CurrentTask() const { return currentTask < 0 ? 0 : tasks[currentTask]; }
uint32_t TaskManager::OnlineProcessors() const { return 1 + applicationProcessorCount; }

bool TaskManager::RunSelfTests(GlobalDescriptorTable* gdt) {
    TaskManager manager;
    Task first(gdt, SelfTestEntry), second(gdt, SelfTestEntry);
    CPUState boot = {}, firstFrame = {}, secondFrame = {};
    if (manager.BootHasReadyTask()) return false;
    if (manager.Schedule(&boot) != &boot || manager.Ticks() != 1) return false;
    if (!manager.AddTask(&first) || !manager.AddTask(&second)
        || manager.AddTask(&first) || manager.AddTask(0)) return false;
    if (manager.SetAffinity(&first, 2) || manager.SetAffinity(&first, 3)
        || !manager.SetAffinity(&first, 1)) return false;
    if (!manager.BootHasReadyTask() || !manager.SleepTask(&first, 1) || !manager.SleepTask(&second, 1)
        || manager.BootHasReadyTask() || !manager.WakeTask(&first) || !manager.WakeTask(&second)
        || !manager.BootHasReadyTask()) return false;
    if (manager.Schedule(&boot) != first.cpustate || first.State() != TaskRunning
        || manager.BootHasReadyTask()) return false;
    if (manager.Schedule(&firstFrame) != second.cpustate) return false;
    if (manager.Schedule(&secondFrame) != &boot) return false;
    if (!manager.SleepTask(&first, 3) || manager.SleepTask(&first, 1)) return false;
    if (manager.Schedule(&boot) != &secondFrame) return false;
    if (manager.Schedule(&secondFrame) != &boot) return false;
    if (manager.Schedule(&boot) != &firstFrame) return false;
    if (manager.RemoveTask(&first)) return false;
    if (!manager.TerminateTask(&first)) return false;
    if (manager.Schedule(&firstFrame) != &secondFrame) return false;
    if (!manager.RemoveTask(&first) || manager.TaskCount() != 1) return false;
    if (!manager.TerminateTask(&second) || manager.Schedule(&secondFrame) != &boot) return false;
    if (!manager.RemoveTask(&second) || manager.Schedule(&boot) != &boot) return false;
    if (manager.Ticks() != 10 || first.Statistics().runTicks != 2) return false;
    return !manager.BootHasReadyTask() && manager.OnlineProcessors() == 1;
}
