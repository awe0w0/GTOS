// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <array>
#include <cstdint>
#include <string_view>

#include <process/abi.h>
#include <process/native_window_adapter.h>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/containers/span.h"
#include "third_party/skia/include/core/SkCanvas.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/ozone/platform/gtos/surface_factory_gtos.h"
#include "ui/ozone/public/surface_ozone_canvas.h"

namespace {

void Say(std::string_view line) {
  unsigned operation = GTOS_SYS_WRITE;
  asm volatile("int $0x80" : "+a"(operation)
               : "b"(line.data()), "c"(line.size()) : "cc", "memory");
}

uint64_t Ticks() {
  unsigned hi, lo;
  asm volatile("rdtsc" : "=a"(lo), "=d"(hi) : : "memory");
  return (static_cast<uint64_t>(hi) << 32) | lo;
}

void Report(uint64_t elapsed) {
  constexpr std::string_view hex = "0123456789ABCDEF";
  std::array<char, 17> line;
  auto data = base::span(line);
  for (unsigned i = 0; i < 16; ++i) {
    data[i] = hex[(elapsed >> ((15 - i) * 4)) & 15];
  }
  data.back() = '\n';
  Say(std::string_view(data.data(), data.size()));
}

// The kernel accepts only tightly packed premultiplied pixels and the
// current window's exact size. Check the published generation at each edge.
bool Check(gtos::process::NativeWindowAdapter& window, unsigned generation) {
  GtosWindowInfoResponse info{};
  return window.Info(&info) == 0 && info.frame_generation == generation &&
         info.total == GTOS_WINDOW_LARGE_BYTES && info.progress == 0;
}

}  // namespace

extern "C" int ChromeMain(int argc, const char** argv) {
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);
  gtos::process::NativeWindowAdapter window;
  if (window.CreateLarge(GTOS_WINDOW_LARGE_WIDTH, GTOS_WINDOW_LARGE_HEIGHT) <= 0) {
    return 1;
  }
  ui::SurfaceFactoryGtos factory;
  auto canvas = factory.CreateCanvasForWidget(window.kernel_handle());
  if (!canvas || canvas->GetCanvas()) {
    return 2;
  }
  const gfx::Size size(GTOS_WINDOW_LARGE_WIDTH, GTOS_WINDOW_LARGE_HEIGHT);
  const gfx::Rect full(size);
  const gfx::Rect small(-1, -1, 2, 2);
  canvas->ResizeCanvas(size, 1);
  if (!canvas->GetCanvas() || !Check(window, 0)) {
    return 3;
  }
  canvas->GetCanvas()->clear(SkColorSetRGB(42, 107, 231));
  canvas->PresentCanvas(small);
  if (!Check(window, 1)) {
    return 4;
  }
  canvas->PresentCanvas(gfx::Rect());
  canvas->PresentCanvas(gfx::Rect(size.width(), 0, 7, 10));
  if (!Check(window, 1)) {
    return 5;
  }
  canvas->PresentCanvas(gfx::Rect(size.width() - 5, 20, 10, 15));
  if (!Check(window, 2)) {
    return 6;
  }
  canvas->ResizeCanvas(gfx::Size(), 1);
  canvas->PresentCanvas(full);
  if (canvas->GetCanvas() || !Check(window, 2)) {
    return 7;
  }
  canvas->ResizeCanvas(size, 1);
  canvas->GetCanvas()->clear(SkColorSetARGB(128, 223, 35, 14));
  canvas->PresentCanvas(gfx::Rect());
  if (!Check(window, 3)) {
    return 8;
  }
  canvas->GetCanvas()->clear(SkColorSetRGB(230, 31, 57));
  unsigned generation = 3;
  Say("GTOS CANVAS SMALL FULL TICKS\n");
  for (unsigned round = 0; round < 7; ++round) {
    const uint64_t start = Ticks();
    for (unsigned i = 0; i < 16; ++i) {
      canvas->PresentCanvas(small);
      canvas->PresentCanvas(full);
    }
    Report(Ticks() - start);
    generation += 32;
    if (!Check(window, generation)) {
      return 9;
    }
  }
  if (window.Close() != 0) {
    return 10;
  }
  canvas->PresentCanvas(full);
  Say("GTOS CANVAS GENERATIONS PASS\n");
  return 0;
}
