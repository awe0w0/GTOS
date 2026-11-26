// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <string_view>

#include <process/content_launch_abi.h>
#include <process/thread_abi.h>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/process/kill.h"
#include "base/process/process.h"
#include "base/task/thread_pool/thread_pool_instance.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "mojo/public/cpp/platform/platform_handle.h"

namespace {

template <typename Request>
int LaunchCall(unsigned operation, const Request& request) {
  asm volatile("int $0x80" : "+a"(operation)
               : "b"(&request), "c"(sizeof(request)) : "cc", "memory");
  return static_cast<int>(operation);
}

void Report(std::string_view message) {
  unsigned operation = 0x4701;
  asm volatile("int $0x80" : "+a"(operation)
               : "b"(message.data()), "c"(message.size()) : "cc", "memory");
}

int SleepTicks(unsigned ticks, unsigned version) {
  unsigned operation = GTOS_SYS_THREAD_SLEEP_TICKS;
  asm volatile("int $0x80" : "+a"(operation)
               : "b"(ticks), "c"(version) : "cc", "memory");
  return static_cast<int>(operation);
}

bool CheckSleep() {
  const int zero = SleepTicks(0, GTOS_THREAD_ABI_VERSION);
  if (zero == GTOS_THREAD_ERR_BAD_SIZE) {
    if (SleepTicks(GTOS_THREAD_SLEEP_TICK_LIMIT + 1, GTOS_THREAD_ABI_VERSION) !=
            GTOS_THREAD_ERR_BAD_SIZE ||
        SleepTicks(1, GTOS_THREAD_ABI_VERSION + 1) != GTOS_THREAD_ERR_UNSUPPORTED) {
      return false;
    }
    const auto start = base::TimeTicks::Now();
    if (SleepTicks(2, GTOS_THREAD_ABI_VERSION) != 0 ||
        base::TimeTicks::Now() - start < base::Milliseconds(19)) {
      return false;
    }
    Report("GTOS CHILD LIFECYCLE SLEEP TICKS SUPPORTED\n");
  } else if (zero == GTOS_THREAD_ERR_UNSUPPORTED || zero == GTOS_CONTENT_LAUNCH_ERR_DENIED) {
    Report("GTOS CHILD LIFECYCLE SLEEP TICKS LEGACY\n");
  } else {
    return false;
  }
  const auto start = base::TimeTicks::Now();
  base::PlatformThread::Sleep(base::Milliseconds(17));
  if (base::TimeTicks::Now() - start < base::Milliseconds(17)) {
    return false;
  }
  Report("GTOS CHILD LIFECYCLE PLATFORM SLEEP ELAPSED\n");
  return true;
}

base::Process StartChild(bool parked) {
  static constexpr char kExitArguments[] = "--type=renderer";
  static constexpr char kParkArguments[] =
      "--type=renderer\0--gtos-child-lifecycle-park";
  const GtosContentLaunchRequest launch{
      GTOS_CONTENT_LAUNCH_ABI_VERSION, parked ? 2u : 1u,
      reinterpret_cast<unsigned>(parked ? kParkArguments : kExitArguments),
      parked ? sizeof(kParkArguments) : sizeof(kExitArguments)};
  const int ticket = LaunchCall(GTOS_SYS_CONTENT_LAUNCH, launch);
  if (ticket <= 0) {
    return base::Process();
  }
  GtosContentLaunchResult child{};
  const GtosContentLaunchResultRequest request{
      GTOS_CONTENT_LAUNCH_ABI_VERSION, static_cast<unsigned>(ticket),
      reinterpret_cast<unsigned>(&child), sizeof(child)};
  const base::TimeTicks deadline = base::TimeTicks::Now() + base::Seconds(20);
  for (;;) {
    const int result = LaunchCall(GTOS_SYS_CONTENT_LAUNCH_RESULT, request);
    if (!result && !child.status && child.process_id && child.channel) {
      mojo::ScopedGtosStream channel(child.channel);
      return base::Process(static_cast<base::ProcessHandle>(child.process_id));
    }
    if (result != GTOS_CONTENT_LAUNCH_ERR_PENDING ||
        base::TimeTicks::Now() >= deadline) {
      return base::Process();
    }
    base::PlatformThread::Sleep(base::Milliseconds(10));
  }
}

int RunParent() {
  base::EnsureProcessTerminated(base::Process());
  base::EnsureProcessTerminated(base::Process::Current());
  Report("GTOS CHILD LIFECYCLE INVALID AND CURRENT SURVIVED\n");

  auto exited = StartChild(false);
  int status = 0;
  if (!exited.WaitForExitWithTimeout(base::Seconds(20), &status) || status != 17) {
    return 41;
  }
  base::EnsureProcessTerminated(exited.Duplicate());
  if (!exited.WaitForExitWithTimeout(base::TimeDelta(), &status) || status != 17) {
    return 42;
  }
  Report("GTOS CHILD LIFECYCLE NATURAL EXIT PRESERVED\n");

  auto parked = StartChild(true);
  if (!parked.IsValid() || parked.WaitForExitWithTimeout(base::TimeDelta(), nullptr)) {
    return 43;
  }
  base::EnsureProcessTerminated(parked.Duplicate());
  if (parked.WaitForExitWithTimeout(base::Milliseconds(150), nullptr)) {
    return 44;
  }
  if (!parked.WaitForExitWithTimeout(base::Seconds(10), &status) || status != -1) {
    return 45;
  }
  Report("GTOS CHILD LIFECYCLE GRACE THEN TERMINATION PASS\n");
  return 0;
}

}  // namespace

extern "C" int __wrap_ChromeMain(int argc, const char** argv) {
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);
  if (!CheckSleep()) {
    return 47;
  }
  const auto& command = *base::CommandLine::ForCurrentProcess();
  if (command.GetSwitchValueASCII("type") == "renderer") {
    if (command.HasSwitch("gtos-child-lifecycle-park")) {
      Report("GTOS CHILD LIFECYCLE PARKED\n");
      base::PlatformThread::Sleep(base::Seconds(60));
      return 46;
    }
    Report("GTOS CHILD LIFECYCLE NATURAL EXIT\n");
    return 17;
  }
  base::ThreadPoolInstance::CreateAndStartWithDefaultParams("GtosChildLifecycle");
  const int result = RunParent();
  base::ThreadPoolInstance::Get()->Shutdown();
  return result;
}
