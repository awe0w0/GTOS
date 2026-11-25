// Copyright 2026 The Chromium Authors.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/process_singleton.h"

#include <errno.h>
#include <gtos_file_lock.h>

#include "base/files/file_util.h"
#include "base/threading/scoped_blocking_call.h"

ProcessSingleton::ProcessSingleton(
    const base::FilePath& user_data_dir,
    const NotificationCallback& notification_callback)
    : notification_callback_(notification_callback),
      user_data_dir_(user_data_dir) {}

ProcessSingleton::~ProcessSingleton() = default;

ProcessSingleton::NotifyResult ProcessSingleton::NotifyOtherProcessOrCreate() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (lock_file_.IsValid()) {
    return PROCESS_NONE;
  }

  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  if (!base::CreateDirectory(user_data_dir_)) {
    return LOCK_ERROR;
  }

  const auto lock_path = user_data_dir_.AppendASCII("SingletonLock");
  const int descriptor = gtos_open_locked(lock_path.value().c_str());
  if (descriptor < 0) {
    return errno == EBUSY ? PROFILE_IN_USE : LOCK_ERROR;
  }

  // The kernel drops the lock on last close or when it reaps the owner.
  lock_file_ = base::File(descriptor);
  return PROCESS_NONE;
}

bool ProcessSingleton::Create() {
  return NotifyOtherProcessOrCreate() == PROCESS_NONE;
}

void ProcessSingleton::StartWatching() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // A second launch reports PROFILE_IN_USE until GTOS supports notifications.
}

void ProcessSingleton::Cleanup() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  lock_file_.Close();
}
