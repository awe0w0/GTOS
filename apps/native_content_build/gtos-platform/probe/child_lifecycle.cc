// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <array>
#include <string_view>

#include <process/content_launch_abi.h>
#include <process/thread_abi.h>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/containers/span.h"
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

base::Process StartChild(bool parked, int* launch_error = nullptr) {
  static constexpr char kExitArguments[] = "--type=renderer";
  static constexpr char kParkArguments[] =
      "--type=renderer\0--gtos-child-lifecycle-park";
  const GtosContentLaunchRequest launch{
      GTOS_CONTENT_LAUNCH_ABI_VERSION, parked ? 2u : 1u,
      reinterpret_cast<unsigned>(parked ? kParkArguments : kExitArguments),
      parked ? sizeof(kParkArguments) : sizeof(kExitArguments)};
  const int ticket = LaunchCall(GTOS_SYS_CONTENT_LAUNCH, launch);
  if (ticket <= 0) {
    if (launch_error)
      *launch_error = ticket;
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
      if (launch_error)
        *launch_error = result == 0 ? child.status : result;
      return base::Process();
    }
    base::PlatformThread::Sleep(base::Milliseconds(10));
  }
}

#if defined(GTOS_TEST_RETAINED_CHILDREN)
bool WaitForReap(const base::Process& process) {
  const auto deadline = base::TimeTicks::Now() + base::Seconds(20);
  do {
    GtosContentChildStatus status{};
    const GtosContentChildRequest request{
        GTOS_CONTENT_LAUNCH_ABI_VERSION, static_cast<unsigned>(process.Pid()),
        reinterpret_cast<unsigned>(&status), sizeof(status)};
    if (LaunchCall(GTOS_SYS_CONTENT_CHILD_STATUS, request) != 0 ||
        status.version != GTOS_CONTENT_LAUNCH_ABI_VERSION)
      return false;
    if (status.flags == GTOS_CONTENT_CHILD_REAPED)
      return status.exit_code == 17 && !status.fault_vector;
    base::PlatformThread::Sleep(base::Milliseconds(10));
  } while (base::TimeTicks::Now() < deadline);
  return false;
}

bool CheckRetainedChildren() {
  std::array<base::Process, 64> children;
  for (size_t i = 0; i < children.size(); ++i) {
    int error = 0;
    children[i] = StartChild(false, &error);
    if (!children[i].IsValid()) {
      if (i == 4 && error == GTOS_CONTENT_LAUNCH_ERR_LIMIT)
        Report("GTOS CHILD RECORDS LEGACY LIMIT AT FOUR\n");
      return false;
    }
    if (!WaitForReap(children[i]))
      return false;
  }
  int error = 0;
  if (StartChild(false, &error).IsValid() || error != GTOS_CONTENT_LAUNCH_ERR_LIMIT)
    return false;
  Report("GTOS CHILD RECORDS BOUNDED AT SIXTY-FOUR\n");

  const auto retired = children.front().Pid();
  children.front().Close();
  if (base::Process::Open(retired).IsValid())
    return false;
  auto replacement = StartChild(false);
  if (!replacement.IsValid() || replacement.Pid() <= children.back().Pid() ||
      !WaitForReap(replacement))
    return false;
  for (const auto& child : base::span(children).subspan<1>()) {
    int result = 0;
    if (!child.WaitForExitWithTimeout(base::TimeDelta(), &result) || result != 17)
      return false;
  }
  Report("GTOS CHILD RECORDS RELEASE AND REUSE PASS\n");
  return true;
}
#endif

int RunParent() {
  base::EnsureProcessTerminated(base::Process());
  base::EnsureProcessTerminated(base::Process::Current());
  Report("GTOS CHILD LIFECYCLE INVALID AND CURRENT SURVIVED\n");
#if defined(GTOS_TEST_RETAINED_CHILDREN)
  if (!CheckRetainedChildren())
    return 48;
#endif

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
