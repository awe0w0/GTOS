// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <time.h>

#include <process/monotonic_clock_page.h>

extern "C" int __real_clock_gettime(clockid_t clock, timespec* output) noexcept;

extern "C" int __wrap_clock_gettime(clockid_t clock, timespec* output) noexcept {
  // Retain the SDK's syscall and errno behavior for other clocks and old kernels.
  GtosClockReadResult value;
  if (clock != CLOCK_MONOTONIC || !output ||
      !gtos::clock_page::Read(gtos::clock_page::Map(), value)) {
    return __real_clock_gettime(clock, output);
  }

  constexpr unsigned kMicrosPerSecond = 1000000;
  constexpr unsigned kNanosPerMicro = 1000;
  *output = {static_cast<time_t>(value.microseconds / kMicrosPerSecond),
             static_cast<decltype(output->tv_nsec)>(
                 (value.microseconds % kMicrosPerSecond) * kNanosPerMicro)};
  return 0;
}
