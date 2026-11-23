// Copyright 2026 The Chromium Authors.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "base/process/process.h"

#include <stdlib.h>

#include <algorithm>
#include <utility>

#include <process/content_launch_abi.h>

#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "base/time/time_override.h"

namespace base {
namespace {

int ChildCall(unsigned operation, ProcessHandle handle, unsigned value = 0,
              unsigned bytes = 0) {
  const GtosContentChildRequest request{
      GTOS_CONTENT_LAUNCH_ABI_VERSION, static_cast<unsigned>(handle), value, bytes};
  asm volatile("int $0x80" : "+a"(operation)
               : "b"(&request), "c"(sizeof(request)) : "cc", "memory");
  return static_cast<int>(operation);
}

}  // namespace

Process::Process(ProcessHandle handle) : process_(handle) {}

Process::Process(Process&& other) : process_(other.Release()) {}

Process& Process::operator=(Process&& other) {
  if (this != &other) {
    Close();
    process_ = other.Release();
  }
  return *this;
}

Process::~Process() {
  Close();
}

Process Process::Current() {
  return Process(GetCurrentProcessHandle());
}

Process Process::Open(ProcessId id) {
  if (id == GetCurrentProcId()) {
    return Current();
  }
  return id > 0 && ChildCall(GTOS_SYS_CONTENT_CHILD_RETAIN, id) == 0 ? Process(id) : Process();
}

Process Process::OpenWithExtraPrivileges(ProcessId id) {
  return Open(id);
}

bool Process::CanSetPriority() {
  return false;
}

void Process::TerminateCurrentProcessImmediately(int exit_code) {
  _Exit(exit_code);
}

bool Process::IsValid() const {
  return process_ > kNullProcessHandle;
}

ProcessHandle Process::Handle() const {
  return process_;
}

Process Process::Duplicate() const {
  return IsValid() ? Open(process_) : Process();
}

ProcessHandle Process::Release() {
  return std::exchange(process_, kNullProcessHandle);
}

ProcessId Process::Pid() const {
  return GetProcId(process_);
}

Time Process::CreationTime() const {
  // Process information exposes IDs and limits, but no creation timestamp.
  return Time();
}

bool Process::is_current() const {
  return process_ != kNullProcessHandle && process_ == GetCurrentProcessHandle();
}

void Process::Close() {
  if (IsValid() && !is_current()) {
    ChildCall(GTOS_SYS_CONTENT_CHILD_RELEASE, process_);
  }
  process_ = kNullProcessHandle;
}

bool Process::Terminate(int exit_code, bool wait) const {
  if (is_current()) {
    TerminateCurrentProcessImmediately(exit_code);
  }
  return IsValid() && ChildCall(GTOS_SYS_CONTENT_CHILD_EXIT, process_, static_cast<unsigned>(exit_code)) == 0 &&
         (!wait || WaitForExit(nullptr));
}

bool Process::WaitForExit(int* exit_code) const {
  return WaitForExitWithTimeout(TimeDelta::Max(), exit_code);
}

bool Process::WaitForExitWithTimeout(TimeDelta timeout, int* exit_code) const {
  if (!IsValid() || is_current()) {
    return false;
  }
  const auto start = subtle::TimeTicksNowIgnoringOverride();
  for (;;) {
    GtosContentChildStatus status{};
    if (ChildCall(GTOS_SYS_CONTENT_CHILD_STATUS, process_, reinterpret_cast<unsigned>(&status),
                  sizeof(status)) || status.version != GTOS_CONTENT_LAUNCH_ABI_VERSION) {
      return false;
    }
    if (!(status.flags & GTOS_CONTENT_CHILD_RUNNING)) {
      if (exit_code) {
        *exit_code = static_cast<int>(status.exit_code);
      }
      return true;
    }
    const auto remaining = timeout.is_max() ? timeout :
        timeout - (subtle::TimeTicksNowIgnoringOverride() - start);
    if (!remaining.is_positive()) {
      return false;
    }
    PlatformThread::Sleep(std::min(remaining, Milliseconds(10)));
  }
}

Process::Priority Process::GetPriority() const {
  return Priority::kUserBlocking;
}

bool Process::SetPriority(Priority) {
  return false;
}

int Process::GetOSPriority() const {
  return 0;
}

}  // namespace base
