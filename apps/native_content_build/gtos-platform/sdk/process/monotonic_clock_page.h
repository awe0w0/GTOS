#ifndef GTOS_SDK_MONOTONIC_CLOCK_PAGE_H_
#define GTOS_SDK_MONOTONIC_CLOCK_PAGE_H_

#include <process/clock_abi.h>
#include <process/clock_page_abi.h>

namespace gtos {
namespace clock_page {

inline const GtosClockPage* Map() {
  static unsigned mapped;
  constexpr unsigned kUnavailable = 1;
  unsigned address = __atomic_load_n(&mapped, __ATOMIC_ACQUIRE);
  if (!address) {
    unsigned status = GTOS_SYS_CLOCK_MAP;
    address = GTOS_CLOCK_PAGE_ABI_VERSION;
    asm volatile("int $0x80" : "+a"(status), "+b"(address) : "c"(0U)
                 : "memory", "cc");
    if (status == static_cast<unsigned>(GTOS_CLOCK_ERR_UNSUPPORTED)) {
      address = kUnavailable;
    } else if (status || (address & (GTOS_CLOCK_PAGE_BYTES - 1)) ||
               address < 0x40000000U || address >= 0xC0000000U) {
      return nullptr;
    }
    __atomic_store_n(&mapped, address, __ATOMIC_RELEASE);
  }
  return address == kUnavailable ? nullptr :
      reinterpret_cast<const GtosClockPage*>(address);
}

inline bool Read(const GtosClockPage* page, GtosClockReadResult& result) {
  if (!page || page->version != GTOS_CLOCK_PAGE_ABI_VERSION ||
      page->resolution_us != GTOS_CLOCK_RESOLUTION_US) {
    return false;
  }
  for (unsigned attempt = 0; attempt < 4; ++attempt) {
    const unsigned sequence = __atomic_load_n(&page->sequence, __ATOMIC_ACQUIRE);
    if (sequence & 1U) {
      continue;
    }
    const int status = __atomic_load_n(&page->status, __ATOMIC_RELAXED);
    const unsigned low = __atomic_load_n(&page->microseconds_low, __ATOMIC_RELAXED);
    const unsigned high = __atomic_load_n(&page->microseconds_high, __ATOMIC_RELAXED);
    const unsigned ticks_low = __atomic_load_n(&page->ticks_low, __ATOMIC_RELAXED);
    const unsigned ticks_high = __atomic_load_n(&page->ticks_high, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (sequence != __atomic_load_n(&page->sequence, __ATOMIC_RELAXED)) {
      continue;
    }
    if (status) {
      return false;
    }
    result = {GTOS_CLOCK_ABI_VERSION, GTOS_CLOCK_ID_MONOTONIC,
              GTOS_CLOCK_UNIT_MICROSECONDS, GTOS_CLOCK_SOURCE_PIT_DELIVERED_IRQ,
              GTOS_CLOCK_REQUIRED_CAPABILITIES, GTOS_CLOCK_RESOLUTION_US,
              (static_cast<unsigned long long>(high) << 32) | low,
              (static_cast<unsigned long long>(ticks_high) << 32) | ticks_low,
              GTOS_CLOCK_PIT_INPUT_HZ, GTOS_CLOCK_PIT_DIVISOR};
    return true;
  }
  return false;
}

}  // namespace clock_page
}  // namespace gtos

#endif  // GTOS_SDK_MONOTONIC_CLOCK_PAGE_H_
