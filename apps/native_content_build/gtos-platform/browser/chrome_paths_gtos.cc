// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/common/chrome_paths_internal.h"

#include <string_view>

#include "base/base_paths.h"
#include "base/files/file_path.h"
#include "base/path_service.h"

namespace chrome {
namespace {

bool GetProfileSubdirectory(std::string_view name, base::FilePath* result) {
  base::FilePath profile;
  if (!GetDefaultUserDataDirectory(&profile)) {
    return false;
  }
  *result = profile.AppendASCII(name);
  return true;
}

}  // namespace

bool GetDefaultUserDataDirectory(base::FilePath* result) {
  base::FilePath volume;
  if (!base::PathService::Get(base::DIR_ASSETS, &volume)) {
    return false;
  }
  *result = volume.AppendASCII("chromium-profile");
  return true;
}

void GetUserCacheDirectory(const base::FilePath& profile_dir,
                           base::FilePath* result) {
  *result = profile_dir;
}

bool GetUserDocumentsDirectory(base::FilePath* result) {
  return GetProfileSubdirectory("Documents", result);
}

bool GetUserDownloadsDirectory(base::FilePath* result) {
  return GetProfileSubdirectory("Downloads", result);
}

bool GetUserMusicDirectory(base::FilePath* result) {
  return GetProfileSubdirectory("Music", result);
}

bool GetUserPicturesDirectory(base::FilePath* result) {
  return GetProfileSubdirectory("Pictures", result);
}

bool GetUserVideosDirectory(base::FilePath* result) {
  return GetProfileSubdirectory("Videos", result);
}

bool ProcessNeedsProfileDir(const std::string& process_type) {
  return process_type.empty();
}

}  // namespace chrome
