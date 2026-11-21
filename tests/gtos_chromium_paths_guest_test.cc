// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "base/files/file_util.h"
#include "chrome/common/chrome_paths_internal.h"

#if defined(GTOS_TEST_CHROMIUM_PROFILE_FILES)
#include <process/file_abi.h>

#include <cstring>

namespace {

template <typename Request>
int FileCall(unsigned operation, const Request& request) {
    asm volatile("int $0x80" : "+a"(operation)
                 : "b"(&request), "c"(sizeof(request)) : "memory", "cc");
    return static_cast<int>(operation);
}

unsigned Address(const char* path) {
    return reinterpret_cast<unsigned>(path);
}

unsigned PathBytes(const char* path) {
    return static_cast<unsigned>(std::strlen(path) + 1);
}

int Open(const char* path, unsigned flags) {
    return FileCall(GTOS_SYS_FILE_OPEN, GtosFileOpenRequest{
        GTOS_FILE_ABI_VERSION, Address(path), PathBytes(path), flags});
}

int Rename(const char* from, const char* to) {
    return FileCall(GTOS_SYS_FILE_RENAME, GtosFileRenameRequest{
        GTOS_FILE_ABI_VERSION, Address(from), PathBytes(from), Address(to), PathBytes(to)});
}

int CheckProfileFilePolicy(const base::FilePath& profile) {
    constexpr int kReadOnly = -30;
    constexpr int kBadFile = -9;
    constexpr char asset[] = "/content/index.html";
    constexpr char temporary[] = "/content/chromium-profile/Cache/temporary";
    constexpr char renamed[] = "/content/chromium-profile/Cache/renamed";
    const base::FilePath asset_path(asset);
    std::string before, after;
    const bool existed = base::DirectoryExists(profile);
    if ((!existed && !base::CreateDirectory(profile)) ||
        !base::ReadFileToString(asset_path, &before) || before.empty())
        return 165;

    if (Open(asset, GTOS_FILE_READ_WRITE | GTOS_FILE_TRUNCATE) != kReadOnly ||
        Open("/content/extra", GTOS_FILE_READ | GTOS_FILE_CREATE) != kReadOnly ||
        Open("/content/chromium-profile-extra/escape", GTOS_FILE_WRITE | GTOS_FILE_CREATE) != kReadOnly ||
        Open("/content/chromium-profile/../index.html", GTOS_FILE_WRITE) != kReadOnly ||
        Open("/content/chromium-profile/./escape", GTOS_FILE_WRITE | GTOS_FILE_CREATE) != kReadOnly ||
        Open("/content/chromium-profile//escape", GTOS_FILE_WRITE | GTOS_FILE_CREATE) != kReadOnly)
        return 166;

    const int opened = Open(asset, GTOS_FILE_READ);
    if (opened <= 0) return 169;
    const unsigned handle = static_cast<unsigned>(opened);
    const int truncated = FileCall(GTOS_SYS_FILE_TRUNCATE, GtosFileTruncateRequest{
        GTOS_FILE_ABI_VERSION, handle, 0});
    if (FileCall(GTOS_SYS_FILE_CLOSE, GtosFileControlRequest{GTOS_FILE_ABI_VERSION, handle}) != 0 ||
        truncated != kBadFile)
        return 169;

    if (FileCall(GTOS_SYS_FILE_REMOVE_TYPED, GtosFileRemoveTypedRequest{
            GTOS_FILE_ABI_VERSION, Address(asset), sizeof(asset), GTOS_FILE_TYPE_REGULAR}) != kReadOnly ||
        FileCall(GTOS_SYS_FILE_REMOVE, GtosFilePathRequest{
            GTOS_FILE_ABI_VERSION, Address(profile.value().c_str()), PathBytes(profile.value().c_str())}) != kReadOnly ||
        FileCall(GTOS_SYS_FILE_MKDIR, GtosFilePathRequest{
            GTOS_FILE_ABI_VERSION, Address("/content/escape"), sizeof("/content/escape")}) != kReadOnly)
        return 167;

    auto cache = profile.AppendASCII("Cache");
    if (!base::CreateDirectory(cache) || !base::WriteFile(base::FilePath(temporary), "cache entry") ||
        Rename(asset, renamed) != kReadOnly || Rename(temporary, asset) != kReadOnly ||
        Rename(temporary, renamed) != 0 ||
        !base::ReadFileToString(base::FilePath(renamed), &after) || after != "cache entry" ||
        !base::DeleteFile(base::FilePath(renamed)) || !base::DeleteFile(cache))
        return 168;
    if (!existed || !base::ReadFileToString(asset_path, &after) || after != before ||
        base::PathExists(base::FilePath("/content/extra")) || base::PathExists(profile.AppendASCII("escape")))
        return 169;
    return 0;
}

}  // namespace
#endif

int TestChromiumPaths() {
    base::FilePath profile;
    if (!chrome::GetDefaultUserDataDirectory(&profile) ||
        profile.value() != "/content/chromium-profile")
        return 160;
#if defined(GTOS_TEST_CHROMIUM_PROFILE_FILES)
    if (int error = CheckProfileFilePolicy(profile)) return error;
#endif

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
