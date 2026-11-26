// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <stdint.h>
#include <time.h>

extern "C" {
// The SDK exposes UTC as local time.
long timezone = 0;

double difftime(time_t end, time_t start) noexcept {
  // Subtract before converting to double without overflowing signed time_t.
  const auto end_bits = static_cast<uint64_t>(end);
  const auto start_bits = static_cast<uint64_t>(start);
  if (end >= start) {
    return static_cast<double>(end_bits - start_bits);
  }
  return -static_cast<double>(start_bits - end_bits);
}
}
