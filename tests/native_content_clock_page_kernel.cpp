#define NativeProcessSmoke ClockPageUnusedBaseline
#include "native_process_smoke.cpp"
#undef NativeProcessSmoke
#include "../apps/native_content_build/gtos-platform/probe/memory_record.h"

namespace {
    void FinishClockPage(bool pass) __attribute__((noreturn));
    void FinishClockPage(bool pass) {
        printf(pass ? (char*)"NATIVE CLOCK PAGE PASS\n" : (char*)"NATIVE CLOCK PAGE FAIL\n");
        asm volatile("outl %0,%1" : : "a"(pass ? 0x10U : 0x20U), "Nd"((uint16_t)0xf4));
        for (;;) asm volatile("cli; hlt");
    }
    void RequireClockPage(bool value, const char* reason) {
        if (value) return;
        printf((char*)"NATIVE CLOCK PAGE REJECT ");
        printf((char*)reason);
        printf((char*)"\n");
        FinishClockPage(false);
    }
}

extern "C" void NativeProcessSmoke(void* multiboot, uint32_t magic) {
    GlobalDescriptorTable gdt;
    TaskManager tasks;
    InterruptsManager interrupts(0x20, &gdt, &tasks);
    SyscallHandler syscalls(&interrupts, 0x80);
    PhysicalMemoryManager frames;
    RequireClockPage(frames.initialize(multiboot, magic, (uint32_t)&kernel_start,
        (uint32_t)&kernel_end), "frames");
    KernelPaging paging;
    const PagingConfig config = {(uint32_t)&kernel_start, (uint32_t)&kernel_end,
        (uint32_t)&kernel_readonly_start, (uint32_t)&kernel_readonly_end,
        (const MultibootInfo*)multiboot, 0, 0};
    NativeRuntime runtime;
    RequireClockPage(paging.prepareIdentity(frames, config) && runtime.PrepareStacks(paging, frames)
        && paging.enable() && paging.sealForSharedProcessors(), "paging and stacks");
    RequireClockPage(runtime.Activate(tasks, gdt, paging, frames, NativeFpSse2), "runtime");
    const uint32_t baseline = frames.getStatistics().freeFrames;
    const auto* boot = static_cast<const MultibootInfo*>(multiboot);
    RequireClockPage((boot->flags & 8) && boot->moduleCount == 2, "two ELF modules");
    const auto* modules = reinterpret_cast<const MultibootModule*>(boot->modules);
    uint32_t ids[2] = {};
    static uint8_t image[65536];
    for (uint32_t mode = 0; mode < 2; ++mode) {
        const auto& module = modules[mode];
        RequireClockPage(module.end > module.start && module.end - module.start <= sizeof(image),
                         "bounded ELF");
        const uint32_t bytes = module.end - module.start;
        for (uint32_t i = 0; i < bytes; ++i) image[i] = ((const uint8_t*)module.start)[i];
        RequireClockPage(runtime.CreateElf(image, bytes, ids[mode]), "ELF admission");
    }
    interrupts.Activate();
    const NativeStatus writer = WaitStopped(runtime, tasks, ids[1]);
    gtos_perfetto_probe::Record records[2] = {};
    NativeStatus reader = {};
    const uint32_t started = tasks.Ticks();
    do {
        RequireClockPage(runtime.Status(ids[0], reader) && runtime.ReadMemory(ids[0],
            gtos_perfetto_probe::RecordAddress, &records[0], sizeof(records[0])), "reader record");
        if (!reader.live || records[0].stage == 2) break;
        WaitTicks(tasks, 1);
    } while (tasks.Ticks() - started < 100);
    RequireClockPage(runtime.ReadMemory(ids[1], gtos_perfetto_probe::RecordAddress,
        &records[1], sizeof(records[1])), "writer record");
    RequireClockPage(records[0].version == 1 && records[0].mode == 0 &&
        records[0].stage == 2 && records[0].checks == 9 && !records[0].failures &&
        reader.live && reader.observedCs == 0x23, "clock bracketing and advancing snapshot");
    RequireClockPage(records[1].version == 1 && records[1].mode == 1 &&
        records[1].stage == 1 && records[1].checks == 5 && !records[1].failures &&
        writer.observedCs == 0x23 && writer.observedCr3 == writer.directory &&
        writer.exitCode == 0x8000000EU && writer.faultVector == 14 &&
        (writer.faultError & 7) == 7 && writer.faultAddress == records[1].base &&
        writer.faultAddress == records[1].fault_address, "CPL3 write protection");
    RequireClockPage(runtime.Reap() == 1 && runtime.OccupiedSlots() == 1,
                     "reap faulted reader while another mapping remains");
    GtosClockPage previous{}, next{};
    RequireClockPage(runtime.ReadMemory(ids[0], records[0].base, &previous, sizeof(previous)),
                     "surviving mapping remains readable");
    WaitTicks(tasks, 1);
    RequireClockPage(runtime.ReadMemory(ids[0], records[0].base, &next, sizeof(next)) &&
        next.sequence != previous.sequence && !(next.sequence & 1U), "surviving mapping still updates");
    RequireClockPage(runtime.RequestExit(ids[0], 73) && runtime.Reap() == 1 &&
        runtime.OccupiedSlots() == 0 && frames.getStatistics().freeFrames == baseline,
        "last unmap and physical backing recovery");
    printf((char*)"NATIVE CLOCK PAGE reader_checks=00000009 writer_checks=00000005 fault=0000000E\n");
    FinishClockPage(true);
}
