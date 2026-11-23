// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "content/browser/child_process_launcher_helper.h"

#include <string>
#include <utility>

#include <process/content_launch_abi.h>

#include "base/command_line.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "content/browser/child_process_launcher.h"
#include "content/common/pseudonymization_salt.h"
#include "content/public/browser/child_process_termination_info.h"
#include "mojo/public/cpp/platform/platform_channel.h"

namespace content::internal {
namespace {

template <class Request>
int LaunchCall(unsigned operation, const Request& request) {
  asm volatile("int $0x80" : "+a"(operation)
               : "b"(&request), "c"(sizeof(request)) : "cc", "memory");
  return static_cast<int>(operation);
}

bool LaunchChild(const base::CommandLine& command_line, GtosContentLaunchResult& child) {
  const auto& argv = command_line.argv();
  if (argv.size() <= 1 || argv.size() - 1 > GTOS_CONTENT_LAUNCH_ARGUMENT_LIMIT) {
    return false;
  }
  std::string arguments;
  for (auto i = argv.begin() + 1; i != argv.end(); ++i) {
    if (i->size() >= GTOS_CONTENT_LAUNCH_ARGUMENT_BYTES - arguments.size()) {
      return false;
    }
    arguments.append(*i);
    arguments.push_back('\0');
  }
  const int ticket = LaunchCall(GTOS_SYS_CONTENT_LAUNCH, GtosContentLaunchRequest{
      GTOS_CONTENT_LAUNCH_ABI_VERSION, static_cast<unsigned>(argv.size() - 1),
      reinterpret_cast<unsigned>(arguments.data()), static_cast<unsigned>(arguments.size())});
  if (ticket <= 0) {
    return false;
  }
  const GtosContentLaunchResultRequest request{GTOS_CONTENT_LAUNCH_ABI_VERSION,
      static_cast<unsigned>(ticket), reinterpret_cast<unsigned>(&child), sizeof(child)};
  int status = LaunchCall(GTOS_SYS_CONTENT_LAUNCH_RESULT, request);
  while (status == GTOS_CONTENT_LAUNCH_ERR_PENDING) {
    base::PlatformThread::Sleep(base::Milliseconds(10));
    status = LaunchCall(GTOS_SYS_CONTENT_LAUNCH_RESULT, request);
  }
  return !status && !child.status && child.process_id && child.channel;
}

}  // namespace

void ChildProcessLauncherHelper::LaunchGtosChildOnLauncherThread() {
  begin_launch_time_ = base::TimeTicks::Now();
  Process process;
  AddGtosPseudonymizationSaltSwitch(*command_line());
  GtosContentLaunchResult child{};
  if (!LaunchChild(*command_line(), child)) {
    PostLaunchOnLauncherThread(std::move(process), LAUNCH_RESULT_FAILURE);
    return;
  }
  process.process = base::Process(static_cast<base::ProcessHandle>(child.process_id));
  mojo::PlatformChannelEndpoint local(mojo::PlatformHandle(mojo::ScopedGtosStream(child.channel)));
  if (!SendGtosPseudonymizationSalt(child.channel)) {
    process.process.Terminate(RESULT_CODE_NORMAL_EXIT, false);
    PostLaunchOnLauncherThread(Process(), LAUNCH_RESULT_FAILURE);
    return;
  }
  mojo_channel_.emplace(std::move(local), mojo::PlatformChannelEndpoint());
  PostLaunchOnLauncherThread(std::move(process), LAUNCH_RESULT_SUCCESS);
}

ChildProcessTerminationInfo ChildProcessLauncherHelper::GetTerminationInfo(
    const Process& process, bool) {
  ChildProcessTerminationInfo info;
  if (!process.process.IsValid()) {
    info.status = base::TERMINATION_STATUS_LAUNCH_FAILED;
    info.exit_code = LAUNCH_RESULT_FAILURE;
  } else if (!process.process.WaitForExitWithTimeout(base::TimeDelta(), &info.exit_code)) {
    info.status = base::TERMINATION_STATUS_STILL_RUNNING;
  } else if (static_cast<unsigned>(info.exit_code) & 0x80000000U) {
    info.status = base::TERMINATION_STATUS_PROCESS_CRASHED;
  } else if (info.exit_code != RESULT_CODE_NORMAL_EXIT) {
    info.status = base::TERMINATION_STATUS_ABNORMAL_TERMINATION;
  }
  return info;
}

bool ChildProcessLauncherHelper::TerminateProcess(const base::Process& process, int code) {
  return process.Terminate(code, false);
}

void ChildProcessLauncherHelper::ForceNormalProcessTerminationSync(Process process) {
  process.process.Terminate(RESULT_CODE_NORMAL_EXIT, true);
}

void ChildProcessLauncherHelper::ApplyProcessPriorityOnLauncherThread(
    base::Process&, base::Process::Priority) {}

}  // namespace content::internal
