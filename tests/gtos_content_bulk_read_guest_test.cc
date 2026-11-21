#include <process/abi.h>
#include <process/file_abi.h>
#include <process/vm_abi.h>
#include <storage/content_volume_layout.h>
#include <string.h>
#include <unistd.h>

namespace {

constexpr unsigned kFileVersion = GTOS_FILE_ABI_VERSION;
constexpr unsigned kPage = GTOS_VM_PAGE_BYTES;
constexpr unsigned kReadSize = GTOS_FILE_BULK_READ_LIMIT;
constexpr unsigned kFileOffset = 65523;
constexpr int kCursor = 13;
constexpr char kAsset[] = GTOS_CONTENT_ASSET_DIRECTORY "/icudtl.dat";
alignas(kPage) unsigned char buffer[kReadSize + 4];
unsigned char single[GTOS_FILE_TRANSFER_LIMIT];

template <class Request>
int Call(unsigned operation, const Request& request) {
    asm volatile("int $0x80" : "+a"(operation)
                 : "b"(&request), "c"(sizeof(request)) : "cc", "memory");
    return static_cast<int>(operation);
}

template <unsigned Size>
void Say(const char (&message)[Size]) {
    unsigned operation = GTOS_SYS_WRITE;
    asm volatile("int $0x80" : "+a"(operation)
                 : "b"(message), "c"(Size - 1) : "cc", "memory");
}

int Position(unsigned handle, unsigned offset, unsigned whence) {
    return Call(GTOS_SYS_FILE_SEEK, GtosFileSeekRequest{
        kFileVersion, handle, offset, 0, whence});
}

bool MatchesPositionedReads(unsigned handle, unsigned bytes) {
    for (unsigned offset = 0; offset < bytes; offset += sizeof(single)) {
        const unsigned count = bytes - offset < sizeof(single) ? bytes - offset : sizeof(single);
        const GtosFilePositionedTransferRequest request{kFileVersion, handle,
            reinterpret_cast<unsigned>(single), count, kFileOffset + offset, 0};
        if (Call(GTOS_SYS_FILE_READ_AT, request) != static_cast<int>(count) ||
            memcmp(single, buffer + 1 + offset, count) != 0)
            return false;
    }
    return true;
}

bool RefusesSplitRange(unsigned handle) {
    GtosVmReserveResult region{};
    if (Call(GTOS_SYS_VM_RESERVE, GtosVmReserveRequest{GTOS_VM_ABI_VERSION, 2 * kPage,
             kPage, 0, reinterpret_cast<unsigned>(&region)}) != 0)
        return false;
    if (Call(GTOS_SYS_VM_SET_PERMISSIONS,
             GtosVmRangeRequest{GTOS_VM_ABI_VERSION, region.handle, 0, kPage, GTOS_VM_READ_WRITE}) != 0 ||
        Call(GTOS_SYS_VM_SET_PERMISSIONS,
             GtosVmRangeRequest{GTOS_VM_ABI_VERSION, region.handle, kPage, kPage, GTOS_VM_READ}) != 0)
        return false;
    auto* mark = reinterpret_cast<volatile unsigned char*>(region.base + kPage - 1);
    *mark = 0xa7;
    const GtosFilePositionedTransferRequest request{kFileVersion, handle,
        region.base + kPage - 1, kPage + 1, kFileOffset, 0};
    const bool preserved = Call(GTOS_SYS_FILE_READ_BULK_AT, request) ==
        GTOS_FILE_ERR_BAD_ADDRESS && *mark == 0xa7 && Position(handle, 0, 1) == kCursor;
    return Call(GTOS_SYS_VM_RELEASE,
                GtosVmControlRequest{GTOS_VM_ABI_VERSION, region.handle, 0}) == 0 && preserved;
}

}  // namespace

int TestContentBulkRead() {
    const int opened = Call(GTOS_SYS_FILE_OPEN, GtosFileOpenRequest{
        kFileVersion, reinterpret_cast<unsigned>(kAsset), sizeof(kAsset), GTOS_FILE_READ});
    if (opened <= 0) return 40;
    const unsigned handle = static_cast<unsigned>(opened);
    if (Position(handle, kCursor, 0) != kCursor) return 41;

    const unsigned dest = reinterpret_cast<unsigned>(buffer + 1);
    const GtosFilePositionedTransferRequest request{kFileVersion, handle, dest, kReadSize, kFileOffset, 0};
    const int support = Call(GTOS_SYS_FILE_READ_BULK_AT, request);
    if (support != GTOS_FILE_ERR_VERSION && support != static_cast<int>(kReadSize)) return 42;
    const bool bulk = support == static_cast<int>(kReadSize);
    const unsigned expected = bulk ? kReadSize : GTOS_FILE_TRANSFER_LIMIT;
    memset(buffer, 0x5a, sizeof(buffer));
    if (gtos_read_at(opened, buffer + 1, kReadSize, kFileOffset) != static_cast<ssize_t>(expected) ||
        buffer[0] != 0x5a || buffer[expected + 1] != 0x5a ||
        !MatchesPositionedReads(handle, expected) || Position(handle, 0, 1) != kCursor)
        return 43;

    if (Call(GTOS_SYS_FILE_READ_AT, request) != GTOS_FILE_ERR_TOO_LARGE) return 44;
    if (bulk) {
        auto oversized = request;
        ++oversized.bytes;
        if (Call(GTOS_SYS_FILE_READ_BULK_AT, oversized) != GTOS_FILE_ERR_TOO_LARGE ||
            !RefusesSplitRange(handle))
            return 45;
        const int length = Call(GTOS_SYS_FILE_SIZE, GtosFileControlRequest{kFileVersion, handle});
        if (length <= 17) return 46;
        buffer[18] = 0x5a;
        auto tail = request;
        tail.offset_low = static_cast<unsigned>(length) - 17;
        if (Call(GTOS_SYS_FILE_READ_BULK_AT, tail) != 17 || buffer[18] != 0x5a ||
            Position(handle, 0, 1) != kCursor)
            return 46;
    }
    if (Call(GTOS_SYS_FILE_CLOSE, GtosFileControlRequest{kFileVersion, handle}) != 0)
        return 47;
    if (bulk) Say("GTOS BULK FILE READ PASS\n");
    else Say("GTOS LEGACY FILE READ FALLBACK PASS\n");
    return 0;
}
