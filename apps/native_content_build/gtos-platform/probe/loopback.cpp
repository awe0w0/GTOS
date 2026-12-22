#include "memory_record.h"

#include <process/abi.h>
#include <process/content_launch_abi.h>
#include <process/environment_abi.h>
#include <process/event_abi.h>
#include <process/file_abi.h>
#include <process/loopback_abi.h>
#include <process/shared_memory_abi.h>
#include <process/tcp_abi.h>
#include <process/window_abi.h>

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

int CallScalar(unsigned op, unsigned first = 0, unsigned second = 0) {
    asm volatile("int $0x80" : "+a"(op) : "b"(first), "c"(second) : "cc", "memory");
    return static_cast<int>(op);
}

template <unsigned Size>
int OpenFile(const char (&path)[Size], unsigned flags = GTOS_FILE_READ) {
    return Call(GTOS_SYS_FILE_OPEN, GtosFileOpenRequest{GTOS_FILE_ABI_VERSION,
        reinterpret_cast<unsigned>(path), Size, flags});
}

template <unsigned Size>
bool ReadFixture(const char (&path)[Size]) {
    const int fd = OpenFile(path);
    if (fd <= 0) return false;
    const auto handle = static_cast<unsigned>(fd);
    char bytes[2] = {};
    const int count = Call(GTOS_SYS_FILE_READ, GtosFileTransferRequest{GTOS_FILE_ABI_VERSION,
        handle, reinterpret_cast<unsigned>(bytes), sizeof(bytes)});
    return Call(GTOS_SYS_FILE_CLOSE, GtosFileControlRequest{GTOS_FILE_ABI_VERSION, handle}) == 0 &&
        count == 2 && bytes[0] == 'F' && bytes[1] == 'R';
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

int SendShared(unsigned channel, unsigned object) {
    return Call(GTOS_SYS_LOOPBACK_SHARED_SEND, GtosLoopbackSharedRequest{version, channel, object});
}

int SendFile(unsigned channel, unsigned file) {
    return Call(GTOS_SYS_LOOPBACK_FILE_SEND, GtosLoopbackFileRequest{version, channel, file});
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
    if (!Check(SendShared(peer, 0) == GTOS_LOOPBACK_ERR_NOT_CONNECTED)) return 11;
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

int CloseFile(unsigned handle) {
    return Call(GTOS_SYS_FILE_CLOSE, GtosFileControlRequest{GTOS_FILE_ABI_VERSION, handle});
}

int FileByte(unsigned operation, unsigned handle, char& byte) {
    return Call(operation, GtosFileTransferRequest{GTOS_FILE_ABI_VERSION, handle,
        reinterpret_cast<unsigned>(&byte), 1});
}

bool OfferFiles(unsigned channel) {
    const int file = OpenFile("/content/chromium-profile/Preferences", GTOS_FILE_READ_WRITE);
    const int readOnly = OpenFile("/content/icudtl.dat");
    const int unread = OpenFile("/content/Roboto-Regular.ttf");
    constexpr char path[] = "/content";
    const int directory = Call(GTOS_SYS_FILE_DIR_OPEN, GtosFilePathRequest{GTOS_FILE_ABI_VERSION,
        reinterpret_cast<unsigned>(path), sizeof(path)});
    char first = 0;
    return Check(file > 0 && readOnly > 0 && unread > 0 && directory > 0) &&
        Check(FileByte(GTOS_SYS_FILE_READ, file, first) == 1 && first == 'F') &&
        Check(SendFile(channel, directory) == GTOS_FILE_ERR_BAD_HANDLE) &&
        Check(CloseFile(directory) == 0) &&
        Check(SendFile(channel, file) == 0) &&
        Check(CloseFile(file) == GTOS_FILE_ERR_BAD_HANDLE) &&
        Check(SendFile(channel, readOnly) == 0) &&
        Check(SendFile(channel, unread) == 0);
}

bool ConsumeFiles(unsigned channel) {
    GtosLoopbackGrant grant{};
    const auto receive = [&] {
        return Option(GTOS_SYS_LOOPBACK_RECEIVE_GRANT, channel, reinterpret_cast<unsigned>(&grant)) == 1 &&
            grant.kind == GTOS_LOOPBACK_GRANT_FILE && grant.handle;
    };
    char byte = 0;
    char ending = '!';
    return Check(Control(GTOS_SYS_LOOPBACK_SHARED_TAKE, channel) == GTOS_LOOPBACK_ERR_INVALID) &&
        Check(Option(GTOS_SYS_LOOPBACK_RECEIVE_GRANT, channel, 1) == GTOS_LOOPBACK_ERR_BAD_ADDRESS) &&
        Check(receive()) &&
        Check(FileByte(GTOS_SYS_FILE_READ, grant.handle, byte) == 1 && byte == 'R') &&
        Check(FileByte(GTOS_SYS_FILE_WRITE, grant.handle, ending) == 1) &&
        Check(CloseFile(grant.handle) == 0) &&
        Check(receive()) &&
        Check(FileByte(GTOS_SYS_FILE_READ, grant.handle, byte) == 1 && byte == 'F') &&
        Check(FileByte(GTOS_SYS_FILE_WRITE, grant.handle, ending) == GTOS_FILE_ERR_BAD_HANDLE) &&
        Check(CloseFile(grant.handle) == 0);
}

int SendPair(unsigned handle) {
    for (unsigned i = 0; i < sizeof(pairBuffer); ++i) pairBuffer[i] = Pattern(i);
    // The last byte of the user stack is mapped, the following page is not.
    const char* last = reinterpret_cast<const char*>(0xBFFFEFFFU);
    if (!Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, handle, last, 2) == GTOS_LOOPBACK_ERR_BAD_ADDRESS) ||
        !Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, handle, pairBuffer, sizeof(pairBuffer)) ==
        sizeof(pairBuffer)) ||
        !Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, handle, last, 2) == GTOS_LOOPBACK_ERR_BAD_ADDRESS) ||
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
    if (!OfferFiles(handle) ||
        !Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, handle, rest, sizeof(rest)) == prefixBytes) ||
        !Check(Control(GTOS_SYS_LOOPBACK_SHUTDOWN_WRITE, handle) == 0) ||
        !Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, handle, rest, 1) == GTOS_LOOPBACK_ERR_BROKEN_PIPE))
        return 23;
    return 0;
}

int ReceivePair(unsigned handle) {
    // Rejected outputs must leave the first byte and the queue length intact.
    static const char readOnly[] = "read-only destination";
    if (!Check(Option(GTOS_SYS_LOOPBACK_INFO, handle, reinterpret_cast<unsigned>(readOnly)) ==
            GTOS_LOOPBACK_ERR_BAD_ADDRESS) ||
        !Check(Transfer(GTOS_SYS_LOOPBACK_READ, handle, readOnly, 1) == GTOS_LOOPBACK_ERR_BAD_ADDRESS) ||
        !Check(Transfer(GTOS_SYS_LOOPBACK_READ, handle, reinterpret_cast<void*>(0xBFFFEFFFU), 2) ==
            GTOS_LOOPBACK_ERR_BAD_ADDRESS) ||
        !Check(PairRead(handle, pairBuffer, prefixBytes) == prefixBytes && MatchPair(0, prefixBytes)))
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
    if (!ConsumeFiles(handle) || !Check(Control(GTOS_SYS_LOOPBACK_CLOSE, handle) == 0)) return 28;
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

int SendEndpoint(unsigned channel, unsigned endpoint) {
    return Call(GTOS_SYS_LOOPBACK_STREAM_SEND, GtosLoopbackStreamRequest{version, channel, endpoint});
}

int MakePair(GtosLoopbackPair* result) {
    return Call(GTOS_SYS_LOOPBACK_PAIR, GtosLoopbackPairRequest{version, reinterpret_cast<unsigned>(result)});
}

int OfferConnectedEndpoint(unsigned carrier) {
    GtosLoopbackPair pair{};
    if (!Check(MakePair(reinterpret_cast<GtosLoopbackPair*>(1)) == GTOS_LOOPBACK_ERR_BAD_ADDRESS) ||
        !Check(MakePair(&pair) == 0 && pair.first && pair.second && pair.first != pair.second) ||
        !Check(SendEndpoint(carrier, carrier) == GTOS_LOOPBACK_ERR_INVALID)) return 55;
    const int memory = Call(GTOS_SYS_SHARED_MEMORY_CREATE, GtosSharedMemoryCreateRequest{
        GTOS_SHARED_MEMORY_ABI_VERSION, GTOS_SHARED_MEMORY_PAGE_BYTES, GTOS_SHARED_MEMORY_UNSAFE});
    if (!Check(memory > 0) ||
        !Check(SendShared(carrier, memory) == 0 &&
            Call(GTOS_SYS_SHARED_MEMORY_CLOSE, GtosSharedMemoryControlRequest{
                GTOS_SHARED_MEMORY_ABI_VERSION, static_cast<unsigned>(memory)}) == 0) ||
        !Check(SendEndpoint(carrier, pair.second) == 0) ||
        !Check(Control(GTOS_SYS_LOOPBACK_CLOSE, pair.second) == GTOS_LOOPBACK_ERR_BAD_HANDLE) ||
        !Check(SendShared(pair.first, 0) == GTOS_LOOPBACK_ERR_AGAIN)) return 56;
    const char payload = 'D', ready = 'I';
    char reply = 0;
    if (!Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, pair.first, &payload, 1) == 1) ||
        !Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, carrier, &ready, 1) == 1) ||
        !Check(PairRead(pair.first, &reply, 1) == 1 && reply == 'E') ||
        !Check(Control(GTOS_SYS_LOOPBACK_CLOSE, pair.first) == 0)) return 57;
    if (!Check(MakePair(&pair) == 0 && pair.first && pair.second) ||
        !Check(SendEndpoint(carrier, pair.second) == 0) ||
        !Check(WaitPairFlag(pair.first, GTOS_LOOPBACK_PEER_CLOSED)) ||
        !Check(Control(GTOS_SYS_LOOPBACK_CLOSE, pair.first) == 0)) return 58;
    return 0;
}

int AdoptConnectedEndpoint(unsigned carrier) {
    char byte = 0;
    const char reply = 'E';
    GtosLoopbackGrant grant{};
    if (!Check(PairRead(carrier, &byte, 1) == 1 && byte == 'I') ||
        !Check(Option(GTOS_SYS_LOOPBACK_RECEIVE_GRANT, carrier, 1) == GTOS_LOOPBACK_ERR_BAD_ADDRESS) ||
        !Check(Option(GTOS_SYS_LOOPBACK_RECEIVE_GRANT, carrier, reinterpret_cast<unsigned>(&grant)) == 1 &&
            grant.kind == GTOS_LOOPBACK_GRANT_SHARED &&
            Call(GTOS_SYS_SHARED_MEMORY_CLOSE, GtosSharedMemoryControlRequest{
                GTOS_SHARED_MEMORY_ABI_VERSION, grant.handle}) == 0) ||
        !Check(Control(GTOS_SYS_LOOPBACK_SHARED_TAKE, carrier) == GTOS_LOOPBACK_ERR_INVALID) ||
        !Check(Option(GTOS_SYS_LOOPBACK_RECEIVE_GRANT, carrier, reinterpret_cast<unsigned>(&grant)) == 1 &&
            grant.kind == GTOS_LOOPBACK_GRANT_STREAM && grant.handle)) return 59;
    if (!Check(PairRead(grant.handle, &byte, 1) == 1 && byte == 'D') ||
        !Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, grant.handle, &reply, 1) == 1) ||
        !Check(Control(GTOS_SYS_LOOPBACK_CLOSE, grant.handle) == 0) ||
        !Check(WaitPairFlag(carrier, GTOS_LOOPBACK_SHARED_READY)) ||
        !Check(Control(GTOS_SYS_LOOPBACK_CLOSE, carrier) == 0)) return 60;
    return 0;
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
    const int result = child ? AdoptConnectedEndpoint(handle) : OfferConnectedEndpoint(handle);
    if (!result) native_memory_record.stage = 2;
    return result;
}

int Queue(const char* arguments, unsigned bytes, unsigned count) {
    return Call(GTOS_SYS_CONTENT_LAUNCH, GtosContentLaunchRequest{
        GTOS_CONTENT_LAUNCH_ABI_VERSION, count, reinterpret_cast<unsigned>(arguments), bytes});
}

int TakeLaunch(unsigned ticket, GtosContentLaunchResult* result) {
    return Call(GTOS_SYS_CONTENT_LAUNCH_RESULT, GtosContentLaunchResultRequest{
        GTOS_CONTENT_LAUNCH_ABI_VERSION, ticket, reinterpret_cast<unsigned>(result), sizeof(*result)});
}

int ChildControl(unsigned operation, unsigned id, unsigned value = 0) {
    return Call(operation, GtosContentChildRequest{GTOS_CONTENT_LAUNCH_ABI_VERSION, id, value, 0});
}

int ChildStatus(unsigned id, GtosContentChildStatus& result) {
    return Call(GTOS_SYS_CONTENT_CHILD_STATUS, GtosContentChildRequest{
        GTOS_CONTENT_LAUNCH_ABI_VERSION, id, reinterpret_cast<unsigned>(&result), sizeof(result)});
}

bool WaitReaped(unsigned id, unsigned exitCode) {
    for (unsigned attempt = 0; attempt < 10000; ++attempt) {
        GtosContentChildStatus status = {};
        if (ChildStatus(id, status) || status.version != GTOS_CONTENT_LAUNCH_ABI_VERSION) return false;
        if (status.flags == GTOS_CONTENT_CHILD_REAPED)
            return status.exit_code == exitCode && !status.fault_vector;
        Yield();
    }
    return false;
}

int WaitEvent(unsigned handle, unsigned ticks) {
    return Call(GTOS_SYS_EVENT_WAIT, GtosEventWaitRequest{GTOS_EVENT_ABI_VERSION,
        reinterpret_cast<unsigned>(&handle), 1, ticks});
}

int EventControl(unsigned operation, unsigned handle) {
    return Call(operation, GtosEventControlRequest{GTOS_EVENT_ABI_VERSION, handle});
}

constexpr unsigned memoryVersion = GTOS_SHARED_MEMORY_ABI_VERSION;
constexpr unsigned memorySize = GTOS_SHARED_MEMORY_PAGE_BYTES;

int MapShared(unsigned handle, bool writable, unsigned& base) {
    return Call(GTOS_SYS_SHARED_MEMORY_MAP, GtosSharedMemoryMapRequest{
        memoryVersion, handle, 0, memorySize, writable, reinterpret_cast<unsigned>(&base)});
}

bool CloseShared(unsigned handle, unsigned base) {
    return Call(GTOS_SYS_SHARED_MEMORY_UNMAP, GtosSharedMemoryUnmapRequest{
        memoryVersion, base, memorySize}) == 0 &&
        Call(GTOS_SYS_SHARED_MEMORY_CLOSE, GtosSharedMemoryControlRequest{memoryVersion, handle}) == 0;
}

bool OfferShared(unsigned channel) {
    const int handle = Call(GTOS_SYS_SHARED_MEMORY_CREATE,
        GtosSharedMemoryCreateRequest{memoryVersion, memorySize, GTOS_SHARED_MEMORY_WRITABLE});
    unsigned base = 0;
    if (!Check(handle > 0) || !Check(MapShared(handle, true, base) == 0 && base) ||
        !Check(SendShared(channel, handle) == GTOS_SHARED_MEMORY_ERR_PERMISSION)) return false;
    auto* bytes = reinterpret_cast<volatile unsigned char*>(base);
    bytes[0] = 0xA4;
    bytes[memorySize - 1] = 0x7D;
    if (!Check(Call(GTOS_SYS_SHARED_MEMORY_CONVERT, GtosSharedMemoryConvertRequest{
            memoryVersion, static_cast<unsigned>(handle), GTOS_SHARED_MEMORY_READ_ONLY}) == 0)) return false;
    unsigned sent = 0;
    while (sent < GTOS_LOOPBACK_SHARED_LIMIT && SendShared(channel, handle) == 0) ++sent;
    return Check(sent == GTOS_LOOPBACK_SHARED_LIMIT) &&
        Check(SendShared(channel, handle) == GTOS_LOOPBACK_ERR_AGAIN) && Check(CloseShared(handle, base));
}

bool ConsumeShared(unsigned channel) {
    const int handle = Control(GTOS_SYS_LOOPBACK_SHARED_TAKE, channel);
    unsigned base = 0;
    if (!Check(handle > 0) || !Check(MapShared(handle, true, base) == GTOS_SHARED_MEMORY_ERR_PERMISSION && !base) ||
        !Check(MapShared(handle, false, base) == 0 && base)) return false;
    const auto* bytes = reinterpret_cast<const volatile unsigned char*>(base);
    return Check(bytes[0] == 0xA4 && bytes[memorySize - 1] == 0x7D && CloseShared(handle, base));
}

int RunQueuedParent() {
    if (!Check(CallScalar(GTOS_SYS_CONTENT_RENDERER_POLICY) == GTOS_CONTENT_LAUNCH_ERR_DENIED)) return 54;
    const char arguments[] = "--type=renderer\0--probe-marker=gtos-child";
    const char badType[] = "--type=browser";
    const char hiddenType[] = "--\0--type=renderer";
    const char duplicateType[] = "--type=renderer\0-type=utility";
    if (!Check(Queue(arguments, sizeof(arguments), 1) == GTOS_CONTENT_LAUNCH_ERR_INVALID) ||
        !Check(Queue(badType, sizeof(badType), 1) == GTOS_CONTENT_LAUNCH_ERR_INVALID) ||
        !Check(Queue(hiddenType, sizeof(hiddenType), 2) == GTOS_CONTENT_LAUNCH_ERR_INVALID) ||
        !Check(Queue(duplicateType, sizeof(duplicateType), 2) == GTOS_CONTENT_LAUNCH_ERR_INVALID) ||
        !Check(Queue(nullptr, sizeof(arguments), 2) == GTOS_CONTENT_LAUNCH_ERR_BAD_ADDRESS)) return 40;
    const int ticket = Queue(arguments, sizeof(arguments), 2);
    GtosContentLaunchResult child{};
    if (!Check(ticket > 0) ||
        !Check(Queue(arguments, sizeof(arguments), 2) == GTOS_CONTENT_LAUNCH_ERR_BUSY) ||
        !Check(TakeLaunch(ticket + 1, &child) == GTOS_CONTENT_LAUNCH_ERR_NOT_FOUND) ||
        !Check(TakeLaunch(ticket, &child) == GTOS_CONTENT_LAUNCH_ERR_PENDING)) return 41;
    native_memory_record.stage = 1;
    int rc = GTOS_CONTENT_LAUNCH_ERR_PENDING;
    for (unsigned attempt = 0; attempt < 10000 && rc == GTOS_CONTENT_LAUNCH_ERR_PENDING; ++attempt) {
        Yield();
        rc = TakeLaunch(ticket, nullptr);
    }
    if (!Check(rc == GTOS_CONTENT_LAUNCH_ERR_BAD_ADDRESS) ||
        !Check(TakeLaunch(ticket, &child) == 0 && !child.status && child.process_id && child.channel) ||
        !Check(TakeLaunch(ticket, &child) == GTOS_CONTENT_LAUNCH_ERR_NOT_FOUND)) return 42;
    GtosContentChildStatus running = {};
    if (!Check(ChildStatus(child.process_id, running) == 0 && running.flags == GTOS_CONTENT_CHILD_RUNNING &&
        !running.exit_code && !running.fault_vector) ||
        !Check(ChildControl(GTOS_SYS_CONTENT_CHILD_RETAIN, child.process_id) == 0 &&
            ChildControl(GTOS_SYS_CONTENT_CHILD_RELEASE, child.process_id) == 0)) return 49;
    const int readable = Control(GTOS_SYS_LOOPBACK_READ_EVENT, child.channel);
    const int writable = Control(GTOS_SYS_LOOPBACK_WRITE_EVENT, child.channel);
    const int grants = Control(GTOS_SYS_LOOPBACK_SHARED_WRITE_EVENT, child.channel);
    if (!Check(readable > 0 && writable > 0 && readable != writable) ||
        !Check(EventControl(GTOS_SYS_EVENT_SET, readable) == GTOS_EVENT_ERR_PERMISSION) ||
        !Check(WaitEvent(readable, 0) == GTOS_EVENT_ERR_TIMEOUT) ||
        !Check(WaitEvent(writable, 0) == 0) ||
        !Check(grants > 0 && WaitEvent(grants, 0) == 0)) return 43;
    const char request = 'Q';
    char reply = 0;
    if (!OfferShared(child.channel) || !Check(WaitEvent(grants, 0) == GTOS_EVENT_ERR_TIMEOUT) ||
        !Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, child.channel, &request, 1) == 1) ||
        !Check(WaitEvent(readable, 80) == 0) ||
        !Check(Transfer(GTOS_SYS_LOOPBACK_READ, child.channel, &reply, 1) == 1 && reply == 'B') ||
        !Check(WaitEvent(readable, 0) == GTOS_EVENT_ERR_TIMEOUT) ||
        !Check(WaitEvent(grants, 0) == 0)) return 47;
    if (!Check(Control(GTOS_SYS_LOOPBACK_CLOSE, child.channel) == 0 && WaitEvent(readable, 0) == 0) ||
        !Check(EventControl(GTOS_SYS_EVENT_CLOSE, readable) == 0 &&
            EventControl(GTOS_SYS_EVENT_CLOSE, writable) == 0 &&
            EventControl(GTOS_SYS_EVENT_CLOSE, grants) == 0)) return 48;
    native_memory_record.base = child.process_id;
    native_memory_record.fault_address = child.channel;
    if (!Check(WaitReaped(child.process_id, 0))) return 50;

    const char utility[] = "--type=utility\0--probe-marker=gtos-terminate";
    const int second = Queue(utility, sizeof(utility), 2);
    if (!Check(second > ticket)) return 51;
    native_memory_record.stage = 3;
    GtosContentLaunchResult target{};
    rc = GTOS_CONTENT_LAUNCH_ERR_PENDING;
    for (unsigned attempt = 0; attempt < 10000 && rc == GTOS_CONTENT_LAUNCH_ERR_PENDING; ++attempt) {
        Yield();
        rc = TakeLaunch(second, &target);
    }
    if (!Check(rc == 0 && !target.status && target.process_id > child.process_id && target.channel) ||
        !Check(PairRead(target.channel, &reply, 1) == 1 && reply == 'T') ||
        !Check(ChildStatus(target.process_id, running) == 0 && running.flags == GTOS_CONTENT_CHILD_RUNNING) ||
        !Check(ChildControl(GTOS_SYS_CONTENT_CHILD_EXIT, target.process_id, 42) == 0) ||
        !Check(WaitReaped(target.process_id, 42)) ||
        !Check(ChildControl(GTOS_SYS_CONTENT_CHILD_RELEASE, target.process_id) == 0 &&
            Control(GTOS_SYS_LOOPBACK_CLOSE, target.channel) == 0) ||
        !Check(WaitReaped(child.process_id, 0) &&
            ChildControl(GTOS_SYS_CONTENT_CHILD_RELEASE, child.process_id) == 0 &&
            ChildStatus(child.process_id, running) == GTOS_CONTENT_LAUNCH_ERR_NOT_FOUND)) return 52;
    native_memory_record.stage = 2;
    return 0;
}

template <unsigned Size>
bool MatchLaunchEnvironment(const GtosEnvironmentReadResult& environment,
    const char (&expected)[Size], unsigned& handle) {
    if (environment.data_bytes != Size + 8 || environment.data[Size + 7]) return false;
    for (unsigned i = 0; i + 1 < Size; ++i)
        if (environment.data[i] != expected[i]) return false;
    return HexHandle(environment.data + Size - 1, handle);
}

int RunQueuedChild() {
    static GtosEnvironmentReadResult environment;
    constexpr char expected[] = "GTOS_CONTENT_ASSET_DIR=/content\0GTOS_CONTENT_ARG_COUNT=02\0"
        "GTOS_CONTENT_ARG_01=--type=renderer\0GTOS_CONTENT_ARG_02=--probe-marker=gtos-child\0"
        GTOS_CONTENT_CHANNEL_ENV "=";
    constexpr char utility[] = "GTOS_CONTENT_ASSET_DIR=/content\0GTOS_CONTENT_ARG_COUNT=02\0"
        "GTOS_CONTENT_ARG_01=--type=utility\0GTOS_CONTENT_ARG_02=--probe-marker=gtos-terminate\0"
        GTOS_CONTENT_CHANNEL_ENV "=";
    const GtosEnvironmentReadRequest request{GTOS_ENVIRONMENT_ABI_VERSION, 0,
        reinterpret_cast<unsigned>(&environment), sizeof(environment)};
    if (!Check(Call(GTOS_SYS_ENVIRONMENT_READ, request) == 0 && environment.count == 5)) return 44;
    unsigned handle = 0;
    const bool terminated = MatchLaunchEnvironment(environment, utility, handle);
    GtosContentChildStatus status = {};
    if (!Check(terminated || MatchLaunchEnvironment(environment, expected, handle)) ||
        !Check(ChildStatus(1, status) == GTOS_CONTENT_LAUNCH_ERR_DENIED) ||
        !Check(Queue("--type=renderer", sizeof("--type=renderer"), 1) == GTOS_CONTENT_LAUNCH_ERR_DENIED))
        return 45;
    if (terminated) {
        if (!Check(CallScalar(GTOS_SYS_CONTENT_RENDERER_POLICY) == GTOS_CONTENT_LAUNCH_ERR_DENIED))
            return 55;
        const int socket = Control(GTOS_SYS_LOOPBACK_OPEN, 0);
        if (!Check(socket > 0 && Control(GTOS_SYS_LOOPBACK_CLOSE, socket) == 0)) return 56;
        if (!Check(ReadFixture("/content/chromium-profile/Preferences"))) return 58;
        const char reply = 'T';
        if (!Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, handle, &reply, 1) == 1)) return 53;
        native_memory_record.stage = 2;
        for (;;) Yield();
    }
    if (!Check(CallScalar(GTOS_SYS_CONTENT_RENDERER_POLICY) == GTOS_CONTENT_RENDERER_POLICY_VERSION) ||
        !Check(CallScalar(GTOS_SYS_CONTENT_RENDERER_POLICY, 1) == GTOS_CONTENT_LAUNCH_ERR_INVALID) ||
        !Check(Control(GTOS_SYS_LOOPBACK_OPEN, 0) == GTOS_CONTENT_LAUNCH_ERR_DENIED) ||
        !Check(CallScalar(GTOS_SYS_TCP_CONNECT) == GTOS_CONTENT_LAUNCH_ERR_DENIED) ||
        !Check(CallScalar(GTOS_SYS_FILE_WRITE) == GTOS_CONTENT_LAUNCH_ERR_DENIED) ||
        !Check(CallScalar(GTOS_SYS_LOOPBACK_FILE_SEND) == GTOS_CONTENT_LAUNCH_ERR_DENIED) ||
        !Check(CallScalar(GTOS_SYS_WINDOW_CREATE) == GTOS_CONTENT_LAUNCH_ERR_DENIED)) return 57;
    constexpr char profile[] = "/content/chromium-profile/Preferences";
    constexpr char asset[] = "/content/icudtl.dat";
    constexpr char font[] = "/content/Roboto-Regular.ttf";
    GtosFileInfo metadata = {};
    metadata.bytes = 0x1234;
    if (!Check(ReadFixture(asset)) ||
        !Check(ReadFixture(font)) ||
        !Check(OpenFile(font, GTOS_FILE_READ_WRITE) == GTOS_CONTENT_LAUNCH_ERR_DENIED) ||
        !Check(OpenFile("/content/./Roboto-Regular.ttf") == GTOS_CONTENT_LAUNCH_ERR_DENIED) ||
        !Check(OpenFile("/content/Roboto-LICENSE.txt") == GTOS_CONTENT_LAUNCH_ERR_DENIED) ||
        !Check(OpenFile(profile) == GTOS_CONTENT_LAUNCH_ERR_DENIED) ||
        !Check(OpenFile("/content/./icudtl.dat") == GTOS_CONTENT_LAUNCH_ERR_DENIED) ||
        !Check(OpenFile(asset, GTOS_FILE_READ_WRITE) == GTOS_CONTENT_LAUNCH_ERR_DENIED) ||
        !Check(Call(GTOS_SYS_FILE_STAT, GtosFileStatRequest{GTOS_FILE_ABI_VERSION,
            reinterpret_cast<unsigned>(profile), sizeof(profile),
            reinterpret_cast<unsigned>(&metadata), sizeof(metadata)}) == GTOS_CONTENT_LAUNCH_ERR_DENIED &&
            metadata.bytes == 0x1234)) return 59;
    char byte = 0;
    const char reply = 'B';
    const int readable = Control(GTOS_SYS_LOOPBACK_READ_EVENT, handle);
    unsigned delay = 0;
    if (!Check(readable > 0 && WaitEvent(readable, 80) == 0) ||
        !Check(PairRead(handle, &byte, 1) == 1 && byte == 'Q') || !ConsumeShared(handle) ||
        !Check(Call(GTOS_SYS_EVENT_CREATE, GtosEventCreateRequest{GTOS_EVENT_ABI_VERSION, 0,
            reinterpret_cast<unsigned>(&delay)}) == 0 && delay &&
            WaitEvent(delay, 3) == GTOS_EVENT_ERR_TIMEOUT && EventControl(GTOS_SYS_EVENT_CLOSE, delay) == 0) ||
        !Check(Transfer(GTOS_SYS_LOOPBACK_WRITE, handle, &reply, 1) == 1) ||
        !Check(PairRead(handle, &byte, 1) == 0 && Control(GTOS_SYS_LOOPBACK_CLOSE, handle) == 0)) return 46;
    native_memory_record.stage = 2;
    return 0;
}

int RunEventWaiter() {
    unsigned handle = 0, control = 0;
    if (!Check(ReadPair(handle, control))) return 60;
    native_memory_record.stage = 1;
    native_memory_record.base = static_cast<unsigned>(WaitEvent(handle, 160));
    native_memory_record.stage = 4;
    native_memory_record.fault_address = static_cast<unsigned>(WaitEvent(handle, 160));
    native_memory_record.stage = 2;
    return 0;
}

}

extern "C" int NativeEntry() {
    if (GTOS_LOOPBACK_GUEST_MODE == 0) return Listen();
    if (GTOS_LOOPBACK_GUEST_MODE == 1) return Connect();
    if (GTOS_LOOPBACK_GUEST_MODE < 4) return RunPair(GTOS_LOOPBACK_GUEST_MODE == 2);
    if (GTOS_LOOPBACK_GUEST_MODE < 6) return RunConnected(GTOS_LOOPBACK_GUEST_MODE == 5);
    if (GTOS_LOOPBACK_GUEST_MODE == 6) return RunQueuedParent();
    if (GTOS_LOOPBACK_GUEST_MODE == 7) return RunQueuedChild();
    return RunEventWaiter();
}
