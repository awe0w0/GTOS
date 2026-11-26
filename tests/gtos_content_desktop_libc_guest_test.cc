// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <time.h>
#include <wctype.h>

#include <limits>

#include <storage/content_volume_layout.h>

#include "base/files/file_path.h"
#include "base/files/file_util.h"

int TestContentDesktopLibc() {
  volatile int upper = 'A';
  volatile int lower = 'a';
  volatile int punctuation = '?';
  volatile wint_t digit = L'9';
  volatile wint_t space = L' ';
  volatile wint_t full_width_digit = 0xff19;
  if (!isupper(upper) || isupper(lower) || !ispunct(punctuation) ||
      ispunct(upper) || !iswdigit(digit) || iswdigit(full_width_digit) ||
      !iswalnum(digit) || iswalnum(space) || iswalnum(WEOF)) {
    return 106;
  }

  constexpr auto low = std::numeric_limits<time_t>::min();
  constexpr auto high = std::numeric_limits<time_t>::max();
  const double full_range = static_cast<double>(high) - static_cast<double>(low);
  if (timezone != 0 || difftime(high, low) != full_range ||
      difftime(low, high) != -full_range || difftime(high, high - 1) != 1 ||
      difftime(low, low + 1) != -1 || difftime(low, low) != 0) {
    return 107;
  }

  const base::FilePath directory(GTOS_CONTENT_ASSET_DIRECTORY "/sdk-remove");
  const auto child = directory.AppendASCII("child");
  if (!base::CreateDirectory(directory) || !base::WriteFile(child, "kept")) {
    return 108;
  }
  if (remove(directory.value().c_str()) != -1 || errno != ENOTEMPTY ||
      !base::PathExists(child) || remove(child.value().c_str()) != 0 ||
      base::PathExists(child) || remove(child.value().c_str()) != -1 ||
      errno != ENOENT || remove(directory.value().c_str()) != 0 ||
      base::PathExists(directory)) {
    return 109;
  }
  return 0;
}
