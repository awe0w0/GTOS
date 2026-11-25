// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "content/renderer/renderer_main_platform_delegate.h"

#include <process/content_launch_abi.h>

namespace content {

RendererMainPlatformDelegate::RendererMainPlatformDelegate(
    const MainFunctionParams& parameters) {}

RendererMainPlatformDelegate::~RendererMainPlatformDelegate() = default;

void RendererMainPlatformDelegate::PlatformInitialize() {}

void RendererMainPlatformDelegate::PlatformUninitialize() {}

bool RendererMainPlatformDelegate::EnableSandbox() {
  unsigned policy = GTOS_SYS_CONTENT_RENDERER_POLICY;
  asm volatile("int $0x80" : "+a"(policy) : "b"(0), "c"(0) : "cc", "memory");
  return policy == GTOS_CONTENT_RENDERER_POLICY_VERSION;
}

}  // namespace content
