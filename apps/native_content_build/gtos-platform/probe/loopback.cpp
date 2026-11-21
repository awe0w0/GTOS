#include "memory_record.h"

#include <process/abi.h>
#include <process/environment_abi.h>
#include <process/loopback_abi.h>

extern "C" {
__attribute__((section(".data.vm_record"), used))
volatile gtos_perfetto_probe::Record native_memory_record = {1, GTOS_LOOPBACK_GUEST_MODE, 0, 0, 0, 0, 0};
}

namespace {
constexpr unsigned version = GTOS_LOOPBACK_ABI_VERSION;
constexpr unsigned port = 18441;
constexpr unsigned historicalHandle = 1;

template<class Request>
int Call(unsigned op, const Request& request) {
    asm volatile("int $0x80" : "+a"(op)
                 : "b"(&request), "c"(sizeof(request)) : "cc", "memory");
    return static_cast<int>(op);
}

int Control(unsigned op, unsigned handle) {
    return Call(op, GtosLoopbackControlRequest{version, handle});
}

int Option(unsigned op, unsigned handle, unsigned value) {
    return Call(op, GtosLoopbackOptionRequest{version, handle, value});
}

int Transfer(unsigned op, unsigned handle, const void* data, unsigned bytes) {
    return Call(op, GtosLoopbackTransferRequest{
        version, handle, reinterpret_cast<unsigned>(data), bytes});
}

bool Check(bool value) {
    native_memory_record.checks = native_memory_record.checks + 1;
    if (!value) native_memory_record.failures = native_memory_record.failures + 1;
    return value;
}

void Yield() {
    unsigned op = GTOS_SYS_YIELD;
    asm volatile("int $0x80" : "+a"(op) : : "cc", "memory");
}

int Listen() {
    const int handle = Control(GTOS_SYS_LOOPBACK_OPEN, 0);
    if (!Check(handle == static_cast<int>(historicalHandle))) return 1;
    if (!Check(Option(GTOS_SYS_LOOPBACK_BIND, handle, port) == 0) ||
        !Check(Option(GTOS_SYS_LOOPBACK_LISTEN, handle, 2) == 0)) return 2;
    native_memory_record.stage = 1;
    int peer = GTOS_LOOPBACK_ERR_AGAIN;
    for (unsigned wait = 0; wait < 1000 && peer == GTOS_LOOPBACK_ERR_AGAIN; ++wait) {
        Yield();
        peer = Control(GTOS_SYS_LOOPBACK_ACCEPT, handle);
    }
    if (!Check(peer > handle)) return 3;
    const char proof[] = "owned";
    if (!Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, peer, proof, sizeof(proof)) ==
        sizeof(proof))) return 4;
    native_memory_record.stage = 2;
#ifdef GTOS_LOOPBACK_GUEST_WRONG_EXPECTATION
    return 11;
#else
    return 0;
#endif
}

int Connect() {
    if (!Check(Control(GTOS_SYS_LOOPBACK_CLOSE, historicalHandle) == GTOS_LOOPBACK_ERR_BAD_HANDLE) ||
        !Check(Control(GTOS_SYS_LOOPBACK_ACCEPT, historicalHandle) == GTOS_LOOPBACK_ERR_BAD_HANDLE))
        return 5;
    const int handle = Control(GTOS_SYS_LOOPBACK_OPEN, 0);
    if (!Check(handle > static_cast<int>(historicalHandle)) ||
        !Check(Option(GTOS_SYS_LOOPBACK_CONNECT, handle, port) == 0)) return 6;
    char bytes[6] = {};
    int count = GTOS_LOOPBACK_ERR_AGAIN;
    for (unsigned wait = 0; wait < 1000 && count == GTOS_LOOPBACK_ERR_AGAIN; ++wait) {
        Yield();
        count = Transfer(GTOS_SYS_LOOPBACK_READ, handle, bytes, sizeof(bytes));
    }
    if (!Check(count == sizeof(bytes))) return 7;
    const char expected[] = "owned";
    bool equal = true;
    for (unsigned i = 0; i < sizeof(bytes); ++i) equal = equal && bytes[i] == expected[i];
    if (!Check(equal)) return 8;
    count = GTOS_LOOPBACK_ERR_AGAIN;
    for (unsigned wait = 0; wait < 1000 && count == GTOS_LOOPBACK_ERR_AGAIN; ++wait) {
        Yield();
        count = Transfer(GTOS_SYS_LOOPBACK_READ, handle, bytes, sizeof(bytes));
    }
    if (!Check(count == 0) ||
        !Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, handle, bytes, 1) ==
            GTOS_LOOPBACK_ERR_BROKEN_PIPE)) return 9;
    const int revived = Control(GTOS_SYS_LOOPBACK_OPEN, 0);
    if (!Check(revived > handle && Option(GTOS_SYS_LOOPBACK_BIND, revived, port) == 0))
        return 10;
    native_memory_record.stage = 2;
    return 0;
}

constexpr unsigned prefixBytes = 103;
char pairBuffer[GTOS_LOOPBACK_TRANSFER_LIMIT];

bool HexHandle(const char* text, unsigned& handle) {
    handle = 0;
    for (unsigned i = 0; i < 8; ++i) {
        const char c = text[i];
        unsigned digit;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        else return false;
        handle = (handle << 4) | digit;
    }
    return handle != 0;
}

bool ReadPair(unsigned& local, unsigned& remote, bool launched = false) {
    static GtosEnvironmentReadResult result;
    constexpr char key[] = "GTOS_TEST_LOOPBACK_PAIR=";
    constexpr unsigned keyBytes = sizeof(key) - 1;
    constexpr unsigned pairBytes = keyBytes + 17;
    constexpr char channelKey[] = GTOS_CONTENT_CHANNEL_ENV "=";
    constexpr unsigned channelBytes = sizeof(channelKey) - 1;
    if (Call(GTOS_SYS_ENVIRONMENT_READ, GtosEnvironmentReadRequest{
            GTOS_ENVIRONMENT_ABI_VERSION, 0, reinterpret_cast<unsigned>(&result), sizeof(result)}) ||
        result.version != GTOS_ENVIRONMENT_ABI_VERSION || result.offsets[0] ||
        result.count != (launched ? 2U : 1U) ||
        result.data_bytes != pairBytes + (launched ? channelBytes + 9 : 0) ||
        result.data[pairBytes - 1]) return false;
    for (unsigned i = 0; i < keyBytes; ++i)
        if (result.data[i] != key[i]) return false;
    if (!HexHandle(result.data + keyBytes, local) ||
        !HexHandle(result.data + keyBytes + 8, remote) || local == remote) return false;
    if (!launched) return true;
    const char* channel = result.data + pairBytes;
    if (result.offsets[1] != pairBytes || channel[channelBytes + 8]) return false;
    for (unsigned i = 0; i < channelBytes; ++i)
        if (channel[i] != channelKey[i]) return false;
    unsigned bootHandle = 0;
    return HexHandle(channel + channelBytes, bootHandle) && bootHandle == local;
}

int PairRead(unsigned handle, char* bytes, unsigned count) {
    for (unsigned attempt = 0; attempt < 10000; ++attempt) {
        const int result = Transfer(GTOS_SYS_LOOPBACK_READ, handle, bytes, count);
        if (result != GTOS_LOOPBACK_ERR_AGAIN) return result;
        Yield();
    }
    return GTOS_LOOPBACK_ERR_AGAIN;
}

bool WaitPairFlag(unsigned handle, unsigned flag) {
    for (unsigned attempt = 0; attempt < 10000; ++attempt) {
        GtosLoopbackInfo info{};
        if (Option(GTOS_SYS_LOOPBACK_INFO, handle, reinterpret_cast<unsigned>(&info)) ||
            info.local_port || info.peer_port) return false;
        if (info.ready & flag) return true;
        Yield();
    }
    return false;
}

char Pattern(unsigned index) { return static_cast<char>(index * 13 + 7); }

bool MatchPair(unsigned offset, unsigned count) {
    for (unsigned i = 0; i < count; ++i)
        if (pairBuffer[i] != Pattern(offset + i)) return false;
    return true;
}

int SendPair(unsigned handle) {
    for (unsigned i = 0; i < sizeof(pairBuffer); ++i) pairBuffer[i] = Pattern(i);
    if (!Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, handle, pairBuffer, sizeof(pairBuffer)) ==
        sizeof(pairBuffer)) ||
        !Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, handle, pairBuffer, 1) == GTOS_LOOPBACK_ERR_AGAIN))
        return 21;
    native_memory_record.stage = 1;
    char reply = 0;
    if (!Check(PairRead(handle, &reply, 1) == 1 && reply == 'R')) return 22;
    char rest[prefixBytes + 24];
    for (unsigned i = 0; i < sizeof(rest); ++i) rest[i] = Pattern(sizeof(pairBuffer) + i);
#ifdef GTOS_LOOPBACK_GUEST_WRONG_EXPECTATION
    rest[9] ^= 1;
#endif
    if (!Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, handle, rest, sizeof(rest)) == prefixBytes) ||
        !Check(Control(GTOS_SYS_LOOPBACK_SHUTDOWN_WRITE, handle) == 0) ||
        !Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, handle, rest, 1) == GTOS_LOOPBACK_ERR_BROKEN_PIPE))
        return 23;
    return 0;
}

int ReceivePair(unsigned handle) {
    if (!Check(PairRead(handle, pairBuffer, prefixBytes) == prefixBytes && MatchPair(0, prefixBytes)))
        return 24;
    const char reply = 'R';
    if (!Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, handle, &reply, 1) == 1) ||
        !Check(WaitPairFlag(handle, GTOS_LOOPBACK_END_OF_STREAM))) return 25;
    const bool payload = Check(PairRead(handle, pairBuffer, sizeof(pairBuffer)) == sizeof(pairBuffer) &&
        MatchPair(prefixBytes, sizeof(pairBuffer)));
    if (!Check(PairRead(handle, pairBuffer, 1) == 0) ||
        !Check(WaitPairFlag(handle, GTOS_LOOPBACK_PEER_CLOSED) &&
            Transfer(GTOS_SYS_LOOPBACK_WRITE, handle, &reply, 1) == GTOS_LOOPBACK_ERR_BROKEN_PIPE))
        return 27;
    return payload ? 0 : 26;
}

int RunPair(bool sender) {
    unsigned handle = 0, peer = 0;
    GtosLoopbackInfo info{};
    if (!Check(ReadPair(handle, peer)) ||
        !Check(Control(GTOS_SYS_LOOPBACK_CLOSE, peer) == GTOS_LOOPBACK_ERR_BAD_HANDLE) ||
        !Check(Option(GTOS_SYS_LOOPBACK_INFO, handle, reinterpret_cast<unsigned>(&info)) == 0 &&
            !info.local_port && !info.peer_port &&
            info.ready == (GTOS_LOOPBACK_WRITABLE | (sender ? 0U : GTOS_LOOPBACK_READABLE))))
        return 20;
    const int result = sender ? SendPair(handle) : ReceivePair(handle);
    if (!result) native_memory_record.stage = 2;
    return result;
}

int RunConnected(bool child) {
    unsigned handle = 0, peer = 0;
    if (!Check(ReadPair(handle, peer, child)) ||
        !Check(Control(GTOS_SYS_LOOPBACK_CLOSE, peer) == GTOS_LOOPBACK_ERR_BAD_HANDLE)) return 30;
    char request = 'P', reply = 'C';
    if (child) {
        request = 0;
        if (!Check(PairRead(handle, &request, 1) == 1 && request == 'P') ||
            !Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, handle, &reply, 1) == 1)) return 31;
    } else {
        reply = 0;
        if (!Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, handle, &request, 1) == 1) ||
            !Check(PairRead(handle, &reply, 1) == 1 && reply == 'C')) return 32;
    }
    native_memory_record.stage = 2;
    return 0;
}

}

extern "C" int NativeEntry() {
    if (GTOS_LOOPBACK_GUEST_MODE == 0) return Listen();
    if (GTOS_LOOPBACK_GUEST_MODE == 1) return Connect();
    if (GTOS_LOOPBACK_GUEST_MODE < 4) return RunPair(GTOS_LOOPBACK_GUEST_MODE == 2);
    return RunConnected(GTOS_LOOPBACK_GUEST_MODE == 5);
}
