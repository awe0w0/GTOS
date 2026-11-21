#include "memory_record.h"

#include <process/abi.h>
#include <process/monotonic_clock_page.h>

extern "C" {
__attribute__((section(".data.vm_record"), used))
volatile gtos_perfetto_probe::Record native_memory_record = {
    1, GTOS_CLOCK_PAGE_GUEST_MODE, 0, 0, 0, 0, 0};
}

namespace {

int Call(unsigned operation, unsigned& argument, unsigned size) {
  asm volatile("int $0x80" : "+a"(operation), "+b"(argument) : "c"(size)
               : "memory", "cc");
  return static_cast<int>(operation);
}

bool ReadSyscall(GtosClockReadResult& result) {
  GtosClockReadRequest request{GTOS_CLOCK_ABI_VERSION, GTOS_CLOCK_ID_MONOTONIC, 0,
                               reinterpret_cast<unsigned>(&result), sizeof(result)};
  auto address = reinterpret_cast<unsigned>(&request);
  return Call(GTOS_SYS_CLOCK_READ, address, sizeof(request)) == 0;
}

bool Check(bool condition) {
  native_memory_record.checks = native_memory_record.checks + 1;
  if (!condition) {
    native_memory_record.failures = native_memory_record.failures + 1;
  }
  return condition;
}

}  // namespace

extern "C" int NativeEntry() {
  using gtos::clock_page::Map;
  using gtos::clock_page::Read;

  unsigned address = GTOS_CLOCK_PAGE_ABI_VERSION + 1;
  Check(Call(GTOS_SYS_CLOCK_MAP, address, 0) == GTOS_CLOCK_ERR_UNSUPPORTED &&
        address == GTOS_CLOCK_PAGE_ABI_VERSION + 1);
  address = GTOS_CLOCK_PAGE_ABI_VERSION;
  Check(Call(GTOS_SYS_CLOCK_MAP, address, 4) == GTOS_CLOCK_ERR_BAD_SIZE &&
        address == GTOS_CLOCK_PAGE_ABI_VERSION);
  const GtosClockPage* page = Map();
  if (!Check(page != nullptr)) {
    return 1;
  }
  address = GTOS_CLOCK_PAGE_ABI_VERSION;
  Check(Call(GTOS_SYS_CLOCK_MAP, address, 0) == 0 &&
        address == reinterpret_cast<unsigned>(page));
  native_memory_record.base = address;
  GtosClockReadResult before{}, snapshot{}, after{};
  Check(ReadSyscall(before) && Read(page, snapshot) && ReadSyscall(after) &&
        before.microseconds <= snapshot.microseconds &&
        snapshot.microseconds <= after.microseconds &&
        before.delivered_ticks <= snapshot.delivered_ticks &&
        snapshot.delivered_ticks <= after.delivered_ticks);

  if (GTOS_CLOCK_PAGE_GUEST_MODE == 1) {
    native_memory_record.fault_address = address;
    native_memory_record.stage = 1;
    *reinterpret_cast<volatile unsigned*>(address) = 0;
    return 2;
  }

  bool advanced = false;
  for (unsigned step = 0; step < 1024 && !advanced; ++step) {
    unsigned unused = 0;
    Call(GTOS_SYS_YIELD, unused, 0);
    if (Read(page, snapshot)) {
      advanced = snapshot.delivered_ticks > after.delivered_ticks &&
                 snapshot.microseconds > after.microseconds;
    }
  }
  Check(advanced);
  GtosClockPage updating{GTOS_CLOCK_PAGE_ABI_VERSION, 1, 0,
                         GTOS_CLOCK_RESOLUTION_US, 1, 2, 3, 4};
  const auto retained = snapshot.microseconds;
  Check(!Read(&updating, snapshot) && snapshot.microseconds == retained);
  updating.sequence = 2;
  updating.status = GTOS_CLOCK_ERR_OVERFLOW;
  Check(!Read(&updating, snapshot) && snapshot.microseconds == retained);
  updating.status = 0;
#ifdef GTOS_CLOCK_PAGE_GUEST_WRONG_EXPECTATION
  const unsigned long long expected = 0x200000002ULL;
#else
  const unsigned long long expected = 0x200000001ULL;
#endif
  Check(Read(&updating, snapshot) && snapshot.microseconds == expected &&
        snapshot.delivered_ticks == 0x400000003ULL);
  if (native_memory_record.failures) {
    return 1;
  }
  native_memory_record.stage = 2;
  for (;;) {
    unsigned unused = 0;
    Call(GTOS_SYS_YIELD, unused, 0);
  }
}
