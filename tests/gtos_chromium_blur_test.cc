// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Link the unmodified SkBlurEngine.o alongside the GTOS build. Rename its
// exported GetRasterBlurEngine to GtosReferenceBlurEngine and prefix its
// other strong definitions. The raster engine and its algorithms are local.
#include <array>
#include <cstdint>
#include <cstring>
#include <string_view>

#include <process/abi.h>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/containers/span.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "third_party/skia/include/core/SkSurfaceProps.h"
#include "third_party/skia/include/core/SkTileMode.h"
#include "third_party/skia/src/core/SkBlurEngine.h"
#include "third_party/skia/src/core/SkSpecialImage.h"

extern "C" const SkBlurEngine* GtosReferenceBlurEngine();

namespace {

void Say(std::string_view line) {
  unsigned op = GTOS_SYS_WRITE;
  asm volatile("int $0x80" : "+a"(op)
               : "b"(line.data()), "c"(line.size()) : "cc", "memory");
}

uint64_t Ticks() {
  unsigned hi, lo;
  asm volatile("rdtsc" : "=a"(lo), "=d"(hi) : : "memory");
  return (static_cast<uint64_t>(hi) << 32) | lo;
}

void Report(uint64_t value) {
  constexpr std::string_view hex = "0123456789ABCDEF";
  std::array<char, 17> line;
  for (unsigned i = 0; i < 16; ++i) {
    line[i] = hex[(value >> ((15 - i) * 4)) & 15];
  }
  line.back() = '\n';
  Say(std::string_view(line.data(), line.size()));
}

struct Case {
  int width;
  int height;
  SkSize sigma;
  int outset;
};

bool Compare(const Case& c, SkColorType color, bool reverse,
             uint64_t& old_ticks, uint64_t& new_ticks, uint64_t& pixels) {
  SkBitmap src;
  if (!src.tryAllocPixels(SkImageInfo::Make(c.width, c.height, color,
                                            kPremul_SkAlphaType),
                          (c.width + 3) * sizeof(uint32_t))) {
    return false;
  }
  // Padded rows, independent channels, transparent edges and saturated runs.
  for (int y = 0; y < c.height; ++y) {
    for (int x = 0; x < c.width; ++x) {
      uint32_t a = (x * 89 + y * 59) & 255;
      *src.getAddr32(x, y) = (x + y) % 9 == 0 ? 0 :
          x < c.width / 3 ? 0xffffffffu :
          (a << 24) | ((a / 2) << 16) | (a << 8) | (a / 3);
    }
  }
  src.setImmutable();
  auto bounds = SkIRect::MakeWH(c.width, c.height);
  auto dst = bounds.makeOutset(c.outset, c.outset);
  auto input = SkSpecialImages::MakeFromRaster(bounds, src, SkSurfaceProps{});
  if (!input) {
    return false;
  }
  const auto* original = GtosReferenceBlurEngine()->findAlgorithm(c.sigma, color);
  const auto* current = SkBlurEngine::GetRasterBlurEngine()->findAlgorithm(c.sigma, color);
  if (!original || !current || original == current) {
    return false;
  }
  auto render = [&](const SkBlurEngine::Algorithm* algorithm, uint64_t& ticks) {
    auto start = Ticks();
    auto output = algorithm->blur(c.sigma, input, bounds, SkTileMode::kDecal, dst);
    ticks += Ticks() - start;
    return output;
  };
  sk_sp<SkSpecialImage> a, b;
  if (reverse) {
    b = render(current, new_ticks);
    a = render(original, old_ticks);
  } else {
    a = render(original, old_ticks);
    b = render(current, new_ticks);
  }
  SkBitmap left, right;
  if (!a || !b || !SkSpecialImages::AsBitmap(a.get(), &left) ||
      !SkSpecialImages::AsBitmap(b.get(), &right) ||
      left.width() != dst.width() || left.height() != dst.height() ||
      left.dimensions() != right.dimensions()) {
    return false;
  }
  for (int y = 0; y < left.height(); ++y) {
    if (std::memcmp(left.getAddr32(0, y), right.getAddr32(0, y),
                    left.width() * sizeof(uint32_t))) {
      return false;
    }
    pixels += left.width();
  }
  return true;
}

}  // namespace

extern "C" int ChromeMain(int argc, const char** argv) {
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);
  constexpr Case cases[] = {
      {1, 1, {4.f, 4.f}, 9}, {5, 3, {13.f, 12.f}, 18},
      {113, 57, {7.f, 0.f}, 0}, {47, 83, {0.f, 9.f}, 0},
      {52, 34, {6.f, 16.f}, -5}, {67, 37, {12.f, 5.f}, 12},
      {17, 15, {135.f, 0.f}, 0}, {261, 7, {3.f, 3.f}, 0},
      {17, 21, {12.f, 6.f}, 46}, {380, 116, {11.f, 11.f}, 0},
  };
  int number = 0;
  uint64_t pixels = 0, old_ticks = 0, new_ticks = 0;
  for (int pass = 0; pass < 2; ++pass) {
    for (auto color : {kRGBA_8888_SkColorType, kBGRA_8888_SkColorType}) {
      for (const auto& test : cases) {
        ++number;
        if (!Compare(test, color, pass != 0, old_ticks, new_ticks, pixels)) {
          Say("GTOS BLUR MISMATCH\n");
          return number;
        }
      }
    }
  }
  Say("GTOS BLUR PIXELS ");
  Report(pixels);
  Say("GTOS BLUR REFERENCE TICKS ");
  Report(old_ticks);
  Say("GTOS BLUR CURRENT TICKS ");
  Report(new_ticks);
  Say("GTOS BLUR PIXELS PASS\n");
  return 0;
}
