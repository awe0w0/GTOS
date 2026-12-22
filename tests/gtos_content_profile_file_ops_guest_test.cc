// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <array>
#include <string>
#include <string_view>

#include <storage/content_volume_layout.h>

#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/threading/thread_restrictions.h"

int TestContentProfileFileOperations() {
  const base::FilePath root(GTOS_CONTENT_ASSET_DIRECTORY "/profile-file-ops");
  const auto source = root.AppendASCII("source");
  const auto nested = source.AppendASCII("nested");
  const auto top = source.AppendASCII("Preferences");
  const auto missing = source.AppendASCII("missing");
  const std::array<uint8_t, 2> tail{0, '!'};
  constexpr std::string_view expected("first second\0!", 14);
  if (!base::CreateDirectory(nested.AppendASCII("empty")) ||
      !base::WriteFile(nested.AppendASCII("history"), "entry") ||
      !base::WriteFile(top, "first") ||
      !base::AppendToFile(top, std::string_view(" second")) ||
      !base::AppendToFile(top, base::span(tail)) ||
      !base::AppendToFile(top, std::string_view())) {
    return 101;
  }
  std::string data;
  if (!base::ReadFileToString(top, &data) || data != expected ||
      base::AppendToFile(missing, std::string_view("unexpected")) ||
      base::AppendToFile(nested, std::string_view("unexpected")) ||
      base::PathExists(missing)) {
    return 102;
  }
  // Match sqlite_vfs::MakePendingFileSet for a single shader cache connection.
  constexpr uint32_t cache_flags =
      base::File::FLAG_OPEN_ALWAYS | base::File::FLAG_READ |
      base::File::FLAG_WRITE | base::File::FLAG_WIN_SHARE_DELETE |
      base::File::FLAG_CAN_DELETE_ON_CLOSE | base::File::FLAG_WIN_EXCLUSIVE_READ |
      base::File::FLAG_WIN_EXCLUSIVE_WRITE;
  const auto db = root.AppendASCII("cache.db");
  {
    base::File file(db, cache_flags);
    if (!file.IsValid() || !file.created() ||
        file.WriteAtCurrentPos(tail) != tail.size()) {
      return 110;
    }
  }
  {
    std::array<uint8_t, 2> saved{};
    base::File reopened(db, cache_flags);
    if (!reopened.IsValid() || reopened.created() ||
        reopened.ReadAtCurrentPos(saved) != saved.size() || saved != tail) {
      return 111;
    }
  }
  for (uint32_t flag : {base::File::FLAG_DELETE_ON_CLOSE,
                        base::File::FLAG_OPEN, base::File::FLAG_APPEND}) {
    base::File rejected(missing, cache_flags | flag);
    if (rejected.IsValid() ||
        rejected.error_details() != base::File::FILE_ERROR_INVALID_OPERATION ||
        base::PathExists(missing)) {
      return 112;
    }
  }
  {
    constexpr auto exclusive = base::File::LockMode::kExclusive;
    base::File first(db, cache_flags);
    base::File second(db, cache_flags);
    if (!first.IsValid() || !second.IsValid() ||
        first.Lock(base::File::LockMode::kShared) !=
            base::File::FILE_ERROR_INVALID_OPERATION ||
        first.Lock(exclusive) != base::File::FILE_OK ||
        second.Lock(exclusive) != base::File::FILE_ERROR_IN_USE) {
      return 113;
    }
    base::File alias = first.Duplicate();
    first.Close();
    if (!alias.IsValid() || second.Lock(exclusive) != base::File::FILE_ERROR_IN_USE ||
        first.Unlock() != base::File::FILE_ERROR_INVALID_OPERATION ||
        alias.Unlock() != base::File::FILE_OK ||
        second.Lock(exclusive) != base::File::FILE_OK ||
        alias.Lock(exclusive) != base::File::FILE_ERROR_IN_USE) {
      return 114;
    }
    second.Close();
    if (alias.Lock(exclusive) != base::File::FILE_OK ||
        alias.Unlock() != base::File::FILE_OK) {
      return 115;
    }
  }
  {
    base::File original(top, base::File::FLAG_OPEN | base::File::FLAG_READ);
    if (!original.IsValid()) {
      return 106;
    }
    base::File duplicate;
    {
      base::ScopedDisallowBlocking disallow_blocking;
      if (base::File().Duplicate().IsValid()) {
        return 107;
      }
      duplicate = original.Duplicate();
    }
    std::array<uint8_t, 5> first{};
    std::array<uint8_t, 7> second{};
    if (!duplicate.IsValid() ||
        duplicate.GetPlatformFile() == original.GetPlatformFile() ||
        original.ReadAtCurrentPos(first) != first.size() ||
        first != std::array<uint8_t, 5>{'f', 'i', 'r', 's', 't'}) {
      return 108;
    }
    original.Close();
    if (duplicate.ReadAtCurrentPos(second) != second.size() ||
        second != std::array<uint8_t, 7>{' ', 's', 'e', 'c', 'o', 'n', 'd'}) {
      return 109;
    }
  }

  const auto plain = root.AppendASCII("plain");
  const auto copied = root.AppendASCII("copied");
  const auto parent = root.AppendASCII("destination");
  if (!base::CopyDirectory(source, plain, false) ||
      !base::ContentsEqual(top, plain.AppendASCII("Preferences")) ||
      base::PathExists(plain.AppendASCII("nested")) ||
      !base::CopyDirectory(source, copied, true) ||
      !base::DirectoryExists(copied.AppendASCII("nested/empty")) ||
      !base::ContentsEqual(nested.AppendASCII("history"),
                           copied.AppendASCII("nested/history")) ||
      !base::CreateDirectory(parent) ||
      !base::CopyDirectory(source, parent, true) ||
      !base::ContentsEqual(top, parent.AppendASCII("source/Preferences"))) {
    return 103;
  }
  const auto descendant = source.AppendASCII("no-copy");
  if (base::CopyDirectory(source, source, true) ||
      base::CopyDirectory(source, root, true) ||
      base::CopyDirectory(source, descendant, true) ||
      base::PathExists(descendant) ||
      base::CopyDirectory(missing, root.AppendASCII("failed"), true) ||
      base::PathExists(root.AppendASCII("failed")) ||
      base::CopyDirectory(source, top, false)) {
    return 104;
  }
  return base::DeletePathRecursively(root) && !base::PathExists(root) ? 0 : 105;
}
