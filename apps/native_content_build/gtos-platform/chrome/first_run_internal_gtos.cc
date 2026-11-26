// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/first_run/first_run_internal.h"

#include "base/base_paths.h"
#include "base/files/file_path.h"
#include "base/logging.h"
#include "base/path_service.h"
#include "chrome/browser/first_run/upgrade_util.h"
#include "chrome/installer/util/initial_preferences.h"

namespace first_run::internal {

base::FilePath InitialPrefsPath() {
  base::FilePath executable_directory;
  if (!base::PathService::Get(base::DIR_EXE, &executable_directory)) {
    return {};
  }
  return installer::InitialPreferences::Path(executable_directory);
}

}  // namespace first_run::internal

namespace upgrade_util {

bool RelaunchChromeBrowserImpl(const base::CommandLine&) {
  // GTOS admits renderer children from the browser's registered image.
  // A browser restart requires a new desktop launch and profile owner.
  LOG(WARNING) << "Browser relaunch requires restarting it from the GTOS desktop";
  return false;
}

}  // namespace upgrade_util
