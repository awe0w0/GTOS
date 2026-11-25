#ifndef GTOS_PROCESS_CONTENT_LAUNCH_ABI_H
#define GTOS_PROCESS_CONTENT_LAUNCH_ABI_H

#define GTOS_CONTENT_LAUNCH_ABI_VERSION 1U
#define GTOS_SYS_CONTENT_LAUNCH 0x4790U
#define GTOS_SYS_CONTENT_LAUNCH_RESULT 0x4791U
#define GTOS_SYS_CONTENT_CHILD_STATUS 0x4792U
#define GTOS_SYS_CONTENT_CHILD_EXIT 0x4793U
#define GTOS_SYS_CONTENT_CHILD_RETAIN 0x4794U
#define GTOS_SYS_CONTENT_CHILD_RELEASE 0x4795U
#define GTOS_SYS_CONTENT_RENDERER_POLICY 0x4798U
#define GTOS_CONTENT_RENDERER_POLICY_VERSION 1U
#define GTOS_CONTENT_LAUNCH_ARGUMENT_LIMIT 61U
#define GTOS_CONTENT_LAUNCH_ARGUMENT_BYTES 3700U

#define GTOS_CONTENT_LAUNCH_ERR_DENIED (-1)
#define GTOS_CONTENT_LAUNCH_ERR_NOT_FOUND (-2)
#define GTOS_CONTENT_LAUNCH_ERR_EXEC (-8)
#define GTOS_CONTENT_LAUNCH_ERR_PENDING (-11)
#define GTOS_CONTENT_LAUNCH_ERR_BAD_ADDRESS (-14)
#define GTOS_CONTENT_LAUNCH_ERR_BUSY (-16)
#define GTOS_CONTENT_LAUNCH_ERR_INVALID (-22)
#define GTOS_CONTENT_LAUNCH_ERR_UNAVAILABLE (-38)
#define GTOS_CONTENT_LAUNCH_ERR_LIMIT (-75)
#define GTOS_CONTENT_CHILD_RUNNING 1U
#define GTOS_CONTENT_CHILD_REAPED 2U

// With EBX=ECX=0, RENDERER_POLICY returns the active restriction version.
// The kernel applies it before the renderer starts and to all its threads.
// Other callers receive DENIED. Unsupported versions must fail closed.

// The authorized browser root can queue arguments for a new instance of its
// boot-selected executable. Arguments exclude argv[0] and are packed as
// consecutive NUL-terminated strings. A positive result is a request ticket.
typedef struct GtosContentLaunchRequest {
    unsigned version, count, arguments_va, arguments_bytes;
} GtosContentLaunchRequest;

// Polling a pending ticket returns -PENDING. A completed ticket returns zero
// and publishes its result once. An invalid output leaves the ticket intact.
// A successful child has a process ID and a private stream owned by the caller.
typedef struct GtosContentLaunchResultRequest {
    unsigned version, ticket, result_va, result_bytes;
} GtosContentLaunchResultRequest;

typedef struct GtosContentLaunchResult {
    int status;
    unsigned process_id, channel;
} GtosContentLaunchResult;

// Only the authorized browser can observe or stop its launched children.
// STATUS uses value as an output address. EXIT uses an exit code as value.
// RETAIN and RELEASE use zero. Non-STATUS calls require result_bytes zero.
// A successful launch grants one reference. Exit information lasts through
// reaping and slot reuse until the browser releases its last reference.
typedef struct GtosContentChildRequest {
    unsigned version, process_id, value, result_bytes;
} GtosContentChildRequest;

typedef struct GtosContentChildStatus {
    unsigned version, flags, exit_code, fault_vector;
} GtosContentChildStatus;

#ifdef __cplusplus
static_assert(sizeof(GtosContentLaunchRequest) == 16, "content launch request ABI");
static_assert(sizeof(GtosContentLaunchResultRequest) == 16, "content launch result request ABI");
static_assert(sizeof(GtosContentLaunchResult) == 12, "content launch result ABI");
static_assert(sizeof(GtosContentChildRequest) == 16, "content child request ABI");
static_assert(sizeof(GtosContentChildStatus) == 16, "content child status ABI");
#endif

#endif
