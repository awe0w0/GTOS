#ifndef SKIA_EXT_GTOS_DISCARDABLE_PIXELS_H_
#define SKIA_EXT_GTOS_DISCARDABLE_PIXELS_H_

#include <stddef.h>

#include <memory>

#include "base/functional/callback_forward.h"
#include "third_party/skia/include/core/SkTypes.h"

namespace base {
class DiscardableMemory;
}

namespace skia {

// Both Skia and the software compositor cache decoded pixels. No caller
// transfers this allocation to another process. Returns locked or null.
SK_API std::unique_ptr<base::DiscardableMemory> AllocateGtosPixels(
    size_t bytes,
    base::OnceClosure on_no_memory);

}  // namespace skia

#endif  // SKIA_EXT_GTOS_DISCARDABLE_PIXELS_H_
