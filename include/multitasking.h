#ifndef __GTOS__MULTITASKING_H
#define __GTOS__MULTITASKING_H

#include <common/types.h>
#include <gdt.h>
#include <process/native_clock.h>
#include <process/native_cpu_clock.h>

namespace gtos {
    namespace process { class NativeRuntime; }
    // Must match interruptstubs.s. esp/ss are present only on a privilege change;
    // a ring-0 interrupt frame ends at eflags. Initial tasks use those two words
    // as the bootstrap function's return-address and argument stack slots.
    struct CPUState {
        uint32_t gs, fs, es, ds;
        uint32_t eax, ebx, ecx, edx;
        uint32_t esi, edi, ebp;
        uint32_t vector, error;
        uint32_t eip, cs, eflags;
        uint32_t esp, ss;
    } __attribute__((packed));

    static_assert(__builtin_offsetof(CPUState, gs) == 0, "trap gs offset");
    static_assert(__builtin_offsetof(CPUState, fs) == 4, "trap fs offset");
    static_assert(__builtin_offsetof(CPUState, es) == 8, "trap es offset");
    static_assert(__builtin_offsetof(CPUState, ds) == 12, "trap ds offset");
    static_assert(__builtin_offsetof(CPUState, eax) == 16, "trap eax offset");
    static_assert(__builtin_offsetof(CPUState, vector) == 44, "trap vector offset");
    static_assert(__builtin_offsetof(CPUState, error) == 48, "trap error offset");
    static_assert(__builtin_offsetof(CPUState, eip) == 52, "trap eip offset");
    static_assert(__builtin_offsetof(CPUState, eflags) == 60, "trap flags offset");
    static_assert(__builtin_offsetof(CPUState, esp) == 64, "trap user esp offset");
    static_assert(sizeof(CPUState) == 72, "trap privilege frame size");

    enum TaskState { TaskNew, TaskReady, TaskRunning, TaskSleeping, TaskTerminated, TaskOnApplicationProcessor };
    struct TaskStatistics {
        uint32_t runTicks;
        uint32_t dispatches;
        uint32_t yields;
        uint32_t sleeps;
    };
    class TaskManager;

    class Task {
        friend class TaskManager;
        friend class process::NativeRuntime;
        friend struct NativeCpuClockFixture;
        private:
            uint8_t stack[4096] __attribute__((aligned(16)));
            CPUState* cpustate;
            void (*entrypoint)();
            TaskManager* owner;
            int schedulerSlot;
            volatile TaskState state;
            uint32_t wakeTick;
            uint32_t affinityMask;
            TaskStatistics statistics;
            process::NativeCpuClockCounter cpuClock, processCpuClock;
            Task* cpuProcess;
            bool userMode;
            uint32_t directoryAddress, kernelStackTop;
            uint32_t nativeSlot, nativeId, nativeUserSlot;
            void Initialize(uint16_t codeSelector, void (*entry)());
            static void Bootstrap(Task* task) __attribute__((noreturn));
            Task(const Task&);
            Task& operator=(const Task&);
        public:
            Task(GlobalDescriptorTable* gdt, void entrypoint());
            Task(uint16_t codeSelector, void entrypoint());
            ~Task();
            TaskState State() const;
            TaskStatistics Statistics() const;
            uint32_t AffinityMask() const;
            bool UserMode() const;
    };

    // The BSP owns task states and the round robin. The kernel/GUI context
    // remains runnable while an application thread executes on another CPU.
    class TaskManager {
        friend class Task;
        friend class process::NativeRuntime;
        friend struct NativeClockFixture;
        friend struct NativeCpuClockFixture;
        private:
            // Leave room for desktop and kernel tasks alongside the browser.
            static const int MaxTaskCount = 448;
            Task* tasks[MaxTaskCount];
            uint32_t readySlots[(MaxTaskCount + 31) / 32];
            int numTasks;
            int currentTask;
            CPUState* bootContext;
            volatile uint32_t ticks;
            process::NativeClockCounter clock;
            GtosClockPage* clockPage;
            uint32_t bootTicks;
            uint32_t switches;
            GlobalDescriptorTable* nativeGdt;
            uint32_t kernelDirectory, kernelCr0;
            bool nativeFpEnabled;
            process::NativeRuntime* applicationDispatcher;
            CPUState* (*dispatchApplication)(process::NativeRuntime&, bool timer);
            bool (*applicationReturnReady)(process::NativeRuntime&);
            uint32_t applicationProcessorCount;
            CPUState* Dispatch(CPUState* cpustate, bool timer);
            CPUState* DispatchReady(int slot);
            void AccountUserTick(Task&);
            void SetClockPage(GtosClockPage*);
            CPUState* SelectContext(Task* task, CPUState* state);
            int IndexOf(Task* task) const;
            // All changes to the admission order and readiness run on the BSP.
            void SetReadySlot(int slot, bool ready) {
                const uint32_t bit = 1U << (slot % 32);
                uint32_t& word = readySlots[slot / 32];
                if (ready) word |= bit;
                else word &= ~bit;
            }
            void SetTaskState(Task& task, TaskState state) {
                task.state = state;
                SetReadySlot(task.schedulerSlot, state == TaskReady);
            }
            int FirstReady(int begin, int end) const;
            TaskManager(const TaskManager&);
            TaskManager& operator=(const TaskManager&);
        public:
            TaskManager();
            ~TaskManager();
            bool AddTask(Task* task);
            bool RemoveTask(Task* task);
            bool TerminateTask(Task* task);
            // Management request; a running task stops at the next timer IRQ.
            bool SleepTask(Task* task, uint32_t durationTicks);
            bool WakeTask(Task* task);
            // The BSP remains allowed for relay of syscalls and faults.
            bool SetAffinity(Task* task, uint32_t cpuMask);
            // Synchronous task operations. Require interrupts enabled; durations
            // are PIT ticks, not milliseconds. Sleep(0) is a yield.
            bool SleepCurrent(uint32_t durationTicks);
            bool YieldCurrent();
            void ExitCurrent() __attribute__((noreturn));
            CPUState* Schedule(CPUState* cpustate);
            // Used by bounded syscall/fault handlers with IF clear; no fake tick.
            CPUState* Reschedule(CPUState* cpustate);
            // Called from the BSP boot context with interrupts masked.
            bool BootHasReadyTask() const;
            uint32_t Ticks() const;
            // BSP-only, preserves entering IF. Returns 0, BAD_STATE or OVERFLOW.
            int ReadClock(GtosClockReadResult& result) const;
            int ReadCpuClock(uint32_t scope, GtosCpuClockReadResult& result) const;
            uint32_t BootTicks() const;
            uint32_t ContextSwitches() const;
            int TaskCount() const;
            Task* CurrentTask() const;
            uint32_t OnlineProcessors() const;
            // Uses a private scheduler and synthetic frames; never switches the
            // calling CPU or changes the live scheduler's task list.
            static bool RunSelfTests(GlobalDescriptorTable* gdt);
    };
}
#endif
