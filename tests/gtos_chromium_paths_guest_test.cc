// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "base/files/file_util.h"
#include "chrome/common/chrome_paths_internal.h"

int TestChromiumPaths() {
    base::FilePath profile;
    if (!chrome::GetDefaultUserDataDirectory(&profile) ||
        profile.value() != "/content/chromium-profile")
        return 160;

    base::FilePath path;
    if (!chrome::GetUserDocumentsDirectory(&path) || path != profile.AppendASCII("Documents") ||
        !chrome::GetUserDownloadsDirectory(&path) || path != profile.AppendASCII("Downloads") ||
        !chrome::GetUserMusicDirectory(&path) || path != profile.AppendASCII("Music") ||
        !chrome::GetUserPicturesDirectory(&path) || path != profile.AppendASCII("Pictures") ||
        !chrome::GetUserVideosDirectory(&path) || path != profile.AppendASCII("Videos"))
        return 161;

    const base::FilePath explicit_profile = profile.AppendASCII("Second Profile");
    chrome::GetUserCacheDirectory(explicit_profile, &path);
    if (path != explicit_profile || !chrome::ProcessNeedsProfileDir("") ||
        chrome::ProcessNeedsProfileDir("renderer") ||
        chrome::ProcessNeedsProfileDir("utility"))
        return 162;

    if (!base::CreateDirectory(profile)) return 163;
    const base::FilePath probe = profile.AppendASCII("path-provider-probe.txt");
    std::string value;
    constexpr char content[] = "GTOS browser profile";
    if (base::PathExists(probe) || !base::WriteFile(probe, content) ||
        !base::ReadFileToString(probe, &value) || value != content ||
        !base::DeleteFile(probe) || base::PathExists(probe))
        return 164;
    return 0;
}
