#include <process/native_realtime.h>
#include <hardwarecommunication/port.h>
#include <memory/criticalsection.h>
using namespace gtos;
using namespace gtos::process;
using namespace gtos::hardwarecommunication;
namespace {
    uint8_t Register(Port8Bit& index, Port8Bit& data, uint8_t number) {
        // Select with NMI enabled. Never write CMOS data/control registers.
        index.Port8Bit::Write(number);
        return data.Port8Bit::Read();
    }
    bool Sample(Port8Bit& index, Port8Bit& data, NativeRtcSnapshot& result) {
        const uint8_t divider = Register(index, data, 0x0A);
        if (divider & 0x80) return false;
        const NativeRtcSnapshot value = {
            Register(index, data, 0), Register(index, data, 2), Register(index, data, 4),
            Register(index, data, 7), Register(index, data, 8), Register(index, data, 9),
            Register(index, data, 0x32), Register(index, data, 0x0B),
            divider, Register(index, data, 0x0D)};
        if (Register(index, data, 0x0A) != divider
            || Register(index, data, 0x0B) != value.format) return false;
        result = value;
        return true;
    }
}
#ifdef GTOS_NATIVE_RUNTIME_HOST_TEST
// The CMOS is read through port I/O, which a host cannot execute. False is the production answer for "no usable RTC", so
// Activate leaves the realtime clock uninitialised rather than being handed a fabricated calendar.
bool gtos::process::ReadNativeRtc(NativeRtcSnapshot& result) { (void)result; return false; }
#else
bool gtos::process::ReadNativeRtc(NativeRtcSnapshot& result) {
    memory::InterruptGuard guard;
    Port8Bit index(0x70), data(0x71);
    return NativeRealtimeClock::ReadStable([&](NativeRtcSnapshot& value) {
        if (Sample(index, data, value)) return true;
        asm volatile("pause");
        return false;
    }, result);
}
#endif
