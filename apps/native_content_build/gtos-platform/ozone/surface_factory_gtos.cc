// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ui/ozone/platform/gtos/surface_factory_gtos.h"

#include <process/native_window_frame.h>

#include <limits>
#include <memory>
#include <vector>

#include "base/check.h"
#include "base/check_op.h"
#include "third_party/skia/include/core/SkCanvas.h"
#include "third_party/skia/include/core/SkImageInfo.h"
#include "third_party/skia/include/core/SkSurface.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/vsync_provider.h"
#include "ui/ozone/public/surface_ozone_canvas.h"

namespace ui {
namespace {

class GtosCanvas : public SurfaceOzoneCanvas {
 public:
  explicit GtosCanvas(unsigned handle) : handle_(handle) {}

  SkCanvas* GetCanvas() override {
    return surface_ ? surface_->getCanvas() : nullptr;
  }

  void ResizeCanvas(const gfx::Size& viewport, float scale) override {
    surface_.reset();
    frame_published_ = false;
    if (viewport.IsEmpty()) {
      return;
    }
    CHECK_LE(viewport.width(), static_cast<int>(GTOS_WINDOW_LARGE_WIDTH));
    CHECK_LE(viewport.height(), static_cast<int>(GTOS_WINDOW_LARGE_HEIGHT));
    const auto info = SkImageInfo::MakeN32Premul(viewport.width(),
                                               viewport.height());
    pixels_.assign(info.computeMinByteSize(), 0);
    // Pack each damage rect into the front of a full RGBA frame. Shrinking
    // this buffer on small updates would zero-fill it again on a large one.
    window_pixels_.resize(pixels_.size());
    surface_ = SkSurfaces::WrapPixels(info, pixels_.data(), info.minRowBytes());
    CHECK(surface_);
  }

  void PresentCanvas(const gfx::Rect& damage) override {
    if (!surface_) {
      return;
    }
    const gfx::Rect bounds(surface_->width(), surface_->height());
    gfx::Rect region = damage;
    region.Intersect(bounds);
    if (frame_published_ && region.IsEmpty()) {
      return;
    }
    bool use_region = frame_published_ && regions_available_ && region != bounds;
    int result = 0;
    if (use_region) {
      ReadWindowPixels(region);
      result = gtos::process::PresentLargeNativeWindowRegion(
          handle_, region.x(), region.y(), region.width(), region.height(),
          window_pixels_.data());
      if (result == GTOS_WINDOW_ERR_UNSUPPORTED_VERSION) {
        // Old kernels retain the complete-frame path.
        use_region = regions_available_ = false;
      }
    }
    if (!use_region) {
      ReadWindowPixels(bounds);
      result = gtos::process::PresentLargeNativeWindowFrame(
          handle_, window_pixels_.data(),
          static_cast<unsigned>(window_pixels_.size()));
    }
    if (result == 0) {
      frame_published_ = true;
      return;
    }
    if (result == GTOS_WINDOW_ERR_BAD_HANDLE) {
      return;
    }
    if (result == GTOS_WINDOW_ERR_BAD_STATE) {
      GtosWindowInfoResponse info;
      const GtosWindowInfoRequest query{
          GTOS_WINDOW_ABI_VERSION, handle_, reinterpret_cast<unsigned>(&info)};
      const int status = gtos::process::WindowInfo(&query);
      if (status == GTOS_WINDOW_ERR_BAD_HANDLE ||
          (status == 0 && info.lifecycle == GTOS_WINDOW_CLOSING)) {
        return;
      }
    }
    CHECK_EQ(result, 0);
  }

  std::unique_ptr<gfx::VSyncProvider> CreateVSyncProvider() override {
    return nullptr;
  }

 private:
  void ReadWindowPixels(const gfx::Rect& region) {
    // Keep composition in Skia's native format. GTOS accepts packed RGBA8.
    const auto info = SkImageInfo::Make(region.width(), region.height(),
                                        kRGBA_8888_SkColorType,
                                        kPremul_SkAlphaType);
    CHECK(surface_->readPixels(info, window_pixels_.data(), info.minRowBytes(),
                               region.x(), region.y()));
  }

  const unsigned handle_;
  std::vector<unsigned char> pixels_;
  std::vector<unsigned char> window_pixels_;
  sk_sp<SkSurface> surface_;
  bool frame_published_ = false;
  bool regions_available_ = true;
};

}  // namespace

std::unique_ptr<SurfaceOzoneCanvas> SurfaceFactoryGtos::CreateCanvasForWidget(
    gfx::AcceleratedWidget widget) {
  CHECK_GT(widget, 0u);
  CHECK_LE(widget, static_cast<gfx::AcceleratedWidget>(
                       std::numeric_limits<int>::max()));
  return std::make_unique<GtosCanvas>(static_cast<unsigned>(widget));
}

}  // namespace ui
