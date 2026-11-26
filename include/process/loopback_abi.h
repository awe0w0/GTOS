#ifndef GTOS_PROCESS_LOOPBACK_ABI_H
#define GTOS_PROCESS_LOOPBACK_ABI_H

// BSP-local byte streams. Ports name listeners inside this GTOS instance.
#define GTOS_LOOPBACK_ABI_VERSION 1U
#define GTOS_SYS_LOOPBACK_OPEN 0x4770U
#define GTOS_SYS_LOOPBACK_BIND 0x4771U
#define GTOS_SYS_LOOPBACK_LISTEN 0x4772U
#define GTOS_SYS_LOOPBACK_CONNECT 0x4773U
#define GTOS_SYS_LOOPBACK_ACCEPT 0x4774U
#define GTOS_SYS_LOOPBACK_READ 0x4775U
#define GTOS_SYS_LOOPBACK_WRITE 0x4776U
#define GTOS_SYS_LOOPBACK_SHUTDOWN_WRITE 0x4777U
#define GTOS_SYS_LOOPBACK_INFO 0x4778U
#define GTOS_SYS_LOOPBACK_CLOSE 0x4779U
#define GTOS_SYS_LOOPBACK_READ_EVENT 0x477AU
#define GTOS_SYS_LOOPBACK_WRITE_EVENT 0x477BU
#define GTOS_SYS_LOOPBACK_SHARED_SEND 0x477CU
#define GTOS_SYS_LOOPBACK_SHARED_TAKE 0x477DU
#define GTOS_SYS_LOOPBACK_SHARED_WRITE_EVENT 0x477EU
#define GTOS_SYS_LOOPBACK_PAIR 0x477FU
#define GTOS_SYS_LOOPBACK_STREAM_SEND 0x4796U
#define GTOS_SYS_LOOPBACK_RECEIVE_GRANT 0x4797U
#define GTOS_SYS_LOOPBACK_FILE_SEND 0x4799U

// Trusted launch metadata names the child's private connected stream. The
// value consists of eight lowercase hexadecimal digits owned by that child.
#define GTOS_CONTENT_CHANNEL_ENV "GTOS_CONTENT_CHANNEL"

#define GTOS_LOOPBACK_BACKLOG_LIMIT 16U
#define GTOS_LOOPBACK_TRANSFER_LIMIT 4096U
#define GTOS_LOOPBACK_READABLE 1U
#define GTOS_LOOPBACK_WRITABLE 2U
#define GTOS_LOOPBACK_ACCEPTABLE 4U
#define GTOS_LOOPBACK_END_OF_STREAM 8U
#define GTOS_LOOPBACK_PEER_CLOSED 16U
#define GTOS_LOOPBACK_SHARED_READY 32U
#define GTOS_LOOPBACK_SHARED_LIMIT 16U
#define GTOS_LOOPBACK_GRANT_SHARED 1U
#define GTOS_LOOPBACK_GRANT_STREAM 2U
#define GTOS_LOOPBACK_GRANT_FILE 3U

#define GTOS_LOOPBACK_ERR_BAD_HANDLE (-9)
#define GTOS_LOOPBACK_ERR_AGAIN (-11)
#define GTOS_LOOPBACK_ERR_BAD_ADDRESS (-14)
#define GTOS_LOOPBACK_ERR_INVALID (-22)
#define GTOS_LOOPBACK_ERR_LIMIT (-24)
#define GTOS_LOOPBACK_ERR_BROKEN_PIPE (-32)
#define GTOS_LOOPBACK_ERR_UNAVAILABLE (-38)
#define GTOS_LOOPBACK_ERR_ADDRESS_IN_USE (-98)
#define GTOS_LOOPBACK_ERR_NOT_CONNECTED (-107)
#define GTOS_LOOPBACK_ERR_REFUSED (-111)

typedef struct GtosLoopbackControlRequest {
    unsigned version, handle;
} GtosLoopbackControlRequest;

typedef struct GtosLoopbackOptionRequest {
    unsigned version, handle, value;
} GtosLoopbackOptionRequest;

typedef struct GtosLoopbackTransferRequest {
    unsigned version, handle, buffer, bytes;
} GtosLoopbackTransferRequest;

typedef struct GtosLoopbackInfo {
    unsigned local_port, peer_port, ready;
} GtosLoopbackInfo;

typedef struct GtosLoopbackSharedRequest {
    unsigned version, handle, shared_handle;
} GtosLoopbackSharedRequest;

typedef struct GtosLoopbackPairRequest {
    unsigned version, result_va;
} GtosLoopbackPairRequest;

typedef struct GtosLoopbackPair {
    unsigned first, second;
} GtosLoopbackPair;

typedef struct GtosLoopbackStreamRequest {
    unsigned version, handle, endpoint;
} GtosLoopbackStreamRequest;

typedef struct GtosLoopbackFileRequest {
    unsigned version, handle, file;
} GtosLoopbackFileRequest;

typedef struct GtosLoopbackGrant {
    unsigned kind, handle;
} GtosLoopbackGrant;

// OPEN requires handle zero and returns a positive owned handle. BIND takes
// a port (zero selects an ephemeral port) and LISTEN takes a backlog in 1..16.
// CONNECT takes the listening port. ACCEPT returns a new handle or -AGAIN.
// READ/WRITE return a byte count. A nonempty read returns zero at end of stream.
// A full peer buffer and an empty live stream return -AGAIN. Partial transfers
// may occur in either direction. SHUTDOWN_WRITE lets the peer drain before EOF.
// INFO uses OptionRequest.value as the address of a GtosLoopbackInfo result.
// PEER_CLOSED means the remote handle was closed. END_OF_STREAM describes the
// peer's write direction and may be set while queued bytes remain readable.
// READ_EVENT and WRITE_EVENT return an owned, wait-only native event for a
// connected stream. Readable data, EOF, writable capacity, or a terminal write
// error make the corresponding operation ready. Closing the stream wakes both
// events. The caller closes each returned event through the event ABI.
// SHARED_SEND puts a read-only or unsafe-memory grant in the private peer's
// FIFO. SHARED_TAKE transfers one queued grant to the receiver, returns zero
// at EOF, or returns -AGAIN when empty. Read events also signal queued grants.
// SHARED_WRITE_EVENT signals capacity for a grant or a terminal write error.
// PAIR writes two private connected endpoints, both owned by the caller.
// STREAM_SEND moves an inactive private endpoint to the connected peer.
// The moved endpoint must have no watches or queued grants. It cannot be
// either end of the carrier stream. Its byte buffer and connection survive.
// A moved endpoint waits in the carrier's grant FIFO, then belongs to the
// recipient. Additional grants to an endpoint in transit return -AGAIN.
// FILE_SEND moves an owned regular-file handle into the same private FIFO.
// Its open mode and position are preserved. The sender loses ownership on
// success. Closing the receiving stream drops the handle if it was not taken.
// RECEIVE_GRANT uses OptionRequest.value as a GtosLoopbackGrant output.
// It consumes one shared, stream or file grant on return 1, leaves the output
// unchanged at EOF (0) or on error, and preserves grant order.
// SHARED_TAKE leaves a stream or file grant queued and returns -INVALID.
// Byte and grant FIFOs are independent. Close drops any untaken grants.
// All handles are private to the calling process. No endpoint is reachable
// through an external network interface.
#ifdef __cplusplus
static_assert(sizeof(GtosLoopbackControlRequest) == 8, "loopback control ABI");
static_assert(sizeof(GtosLoopbackOptionRequest) == 12, "loopback option ABI");
static_assert(sizeof(GtosLoopbackTransferRequest) == 16, "loopback transfer ABI");
static_assert(sizeof(GtosLoopbackInfo) == 12, "loopback info ABI");
static_assert(sizeof(GtosLoopbackSharedRequest) == 12, "loopback shared request ABI");
static_assert(sizeof(GtosLoopbackPairRequest) == 8, "loopback pair request ABI");
static_assert(sizeof(GtosLoopbackPair) == 8, "loopback pair ABI");
static_assert(sizeof(GtosLoopbackStreamRequest) == 12, "loopback stream request ABI");
static_assert(sizeof(GtosLoopbackFileRequest) == 12, "loopback file request ABI");
static_assert(sizeof(GtosLoopbackGrant) == 8, "loopback grant ABI");
#endif

#endif
