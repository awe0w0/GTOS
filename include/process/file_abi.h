#ifndef GTOS_PROCESS_FILE_ABI_H
#define GTOS_PROCESS_FILE_ABI_H
// Additive IA32 native ABI. EAX=operation, EBX=request VA, ECX=exact bytes.
// EAX=signed result; other registers/segments survive. No caller-supplied owner.
#define GTOS_FILE_ABI_VERSION 1U
#define GTOS_SYS_FILE_OPEN 0x4720U
#define GTOS_SYS_FILE_READ 0x4721U
#define GTOS_SYS_FILE_WRITE 0x4722U
#define GTOS_SYS_FILE_SEEK 0x4723U
#define GTOS_SYS_FILE_CLOSE 0x4724U
#define GTOS_SYS_FILE_SYNC 0x4725U
#define GTOS_SYS_FILE_TRUNCATE 0x4726U
#define GTOS_SYS_FILE_STAT 0x4727U
#define GTOS_SYS_FILE_MKDIR 0x4728U
#define GTOS_SYS_FILE_REMOVE 0x4729U
#define GTOS_SYS_FILE_RENAME 0x472aU
#define GTOS_SYS_FILE_DIR_OPEN 0x472bU
#define GTOS_SYS_FILE_DIR_READ 0x472cU
#define GTOS_SYS_FILE_DIR_REWIND 0x472dU
#define GTOS_SYS_FILE_SIZE 0x472eU
#define GTOS_SYS_FILE_HANDLE_INFO 0x472fU
#define GTOS_SYS_FILE_DUP 0x4740U
#define GTOS_SYS_FILE_REMOVE_TYPED 0x4760U
#define GTOS_SYS_FILE_READ_AT 0x476aU
#define GTOS_SYS_FILE_WRITE_AT 0x476bU
#define GTOS_SYS_FILE_STREAM_MODE 0x476cU
#define GTOS_SYS_FILE_READ_BULK_AT 0x476fU
#define GTOS_SYS_FILE_TRY_LOCK 0x479aU
#define GTOS_SYS_FILE_UNLOCK 0x479bU
#define GTOS_FILE_PATH_LIMIT 512U
#define GTOS_FILE_TRANSFER_LIMIT 4096U
#define GTOS_FILE_BULK_READ_LIMIT 65536U
#define GTOS_FILE_READ 1U
#define GTOS_FILE_WRITE 2U
#define GTOS_FILE_READ_WRITE 3U
#define GTOS_FILE_CREATE 0x100U
#define GTOS_FILE_EXCLUSIVE 0x200U
#define GTOS_FILE_TRUNCATE 0x400U
#define GTOS_FILE_APPEND 0x800U
#define GTOS_FILE_TEMPORARY 0x1000U
#define GTOS_FILE_LOCKED 0x2000U
#define GTOS_FILE_TYPE_REGULAR 1U
#define GTOS_FILE_TYPE_DIRECTORY 2U
#define GTOS_FILE_ERR_BAD_HANDLE (-9)
#define GTOS_FILE_ERR_BAD_ADDRESS (-14)
#define GTOS_FILE_ERR_TOO_LARGE (-7)
#define GTOS_FILE_ERR_UNAVAILABLE (-19)
#define GTOS_FILE_ERR_INVALID (-22)
#define GTOS_FILE_ERR_VERSION (-38)
#define GTOS_FILE_INFO_BYTES 268U

typedef struct GtosFileOpenRequest { unsigned version,path,path_bytes,flags; } GtosFileOpenRequest;
typedef struct GtosFileTransferRequest { unsigned version,handle,buffer,bytes; } GtosFileTransferRequest;
typedef struct GtosFilePositionedTransferRequest {
    unsigned version,handle,buffer,bytes,offset_low,offset_high;
} GtosFilePositionedTransferRequest;
typedef struct GtosFileStreamModeRequest { unsigned version,handle,flags; } GtosFileStreamModeRequest;
typedef struct GtosFileSeekRequest { unsigned version,handle,offset_low,offset_high,whence; } GtosFileSeekRequest;
typedef struct GtosFileControlRequest { unsigned version,handle; } GtosFileControlRequest;
typedef struct GtosFileTruncateRequest { unsigned version,handle,bytes; } GtosFileTruncateRequest;
typedef struct GtosFilePathRequest { unsigned version,path,path_bytes; } GtosFilePathRequest;
typedef struct GtosFileRemoveTypedRequest { unsigned version,path,path_bytes,type; } GtosFileRemoveTypedRequest;
typedef struct GtosFileStatRequest { unsigned version,path,path_bytes,result,result_bytes; } GtosFileStatRequest;
typedef struct GtosFileRenameRequest { unsigned version,old_path,old_bytes,new_path,new_bytes; } GtosFileRenameRequest;
typedef struct GtosFileInfoRequest { unsigned version,handle,result,result_bytes; } GtosFileInfoRequest;
typedef struct GtosFileInfo { unsigned version,type,bytes;char name[256]; } GtosFileInfo;

// Paths include their final NUL, with no earlier NUL, and at least one byte
// before it. Bytes (including UTF-8) are copied unchanged to the actual store.
// Handle info has an empty name; path stat/directory read return the real name.
// Read/write validate the entire requested user range before disk I/O, including
// short reads and EOF. Zero transfers still require an address in the user arena.
// READ_BULK_AT uses the positioned request and leaves the descriptor offset
// unchanged. It accepts up to GTOS_FILE_BULK_READ_LIMIT bytes only on volumes
// configured for bulk reads. Other volumes report GTOS_FILE_ERR_VERSION.
// Descriptors and source/path/output may overlap, after the complete snapshot.
// Validation errors leave file offsets, contents, handles and outputs unchanged;
// actual I/O errors can have partial effects and are propagated, not hidden.
// DIR_READ returns 1 per entry, 0 at EOF; EOF leaves output unchanged.
// Close errors still invalidate the handle. Exit/fault/cancel closes are deferred
// to kernel Reap, which reports aggregate failures through kernel statistics.
// This is a native file service, not a Linux syscall or complete POSIX runtime.
// TEMPORARY requires READ_WRITE|CREATE|EXCLUSIVE without TRUNCATE or APPEND.
// A successful open removes the new directory entry before returning its
// ordinary owned handle. Existing paths are never overwritten. Close/reap
// releases the unnamed file; actual I/O failures can have partial disk effects.
// LOCKED opens exclude other LOCKED opens of the same file, including aliases.
// Dup retains that lock until its last close or owner reap. LOCKED cannot be
// combined with TRUNCATE, APPEND or TEMPORARY. Other opens are unchanged.
// TRY_LOCK and UNLOCK take GtosFileControlRequest. An advisory exclusive lock
// belongs to the open description, contends with LOCKED opens (-16), and may
// be released via any duplicate. UNLOCK cannot drop a lifetime LOCKED lock.
// DUP uses GtosFileControlRequest and returns a new positive owner-scoped handle.
// It shares the same open resource, offset, directory cursor and access mode.
// Closing one duplicate invalidates only that handle; the final close releases
// the real file/directory, even if that close reports an actual I/O error.
// REMOVE_TYPED uses a separate exact-size request; the legacy REMOVE is unchanged.
// After mount/owner, size, snapshot and version checks, validate type (REGULAR or
// DIRECTORY) before copying the path. Stat and remove run under one BSP IF-clear
// service transaction. Wrong type returns -21 (directory) or -20 (not directory)
// without removal. This is not an SMP filesystem concurrency guarantee.
// READ_AT and WRITE_AT run under a single service transaction and leave the
// shared cursor unchanged on success, including EOF. WRITE_AT on an append
// handle has ordinary WRITE semantics: the explicit offset is ignored and the
// cursor advances from the actual end. A disk error may have partial effects.
// STREAM_MODE verifies compatible access for a regular open handle without
// changing its cursor or contents. The optional APPEND flag additionally
// enables atomic append on that shared resource, including any duplicates.
// Append requires write access and is unavailable on a locked handle.
#if defined(__cplusplus)
static_assert(sizeof(unsigned)==4,"File ABI unsigned");
static_assert(sizeof(GtosFileOpenRequest)==16,"File open ABI");
static_assert(sizeof(GtosFileTransferRequest)==16,"File transfer ABI");
static_assert(sizeof(GtosFilePositionedTransferRequest)==24,"Positioned file transfer ABI");
static_assert(sizeof(GtosFileStreamModeRequest)==12,"File stream mode ABI");
static_assert(sizeof(GtosFileSeekRequest)==20,"File seek ABI");
static_assert(sizeof(GtosFileControlRequest)==8,"File control ABI");
static_assert(sizeof(GtosFileTruncateRequest)==12,"File truncate ABI");
static_assert(sizeof(GtosFilePathRequest)==12,"File path ABI");
static_assert(sizeof(GtosFileRemoveTypedRequest)==16,"Typed file remove ABI");
static_assert(__builtin_offsetof(GtosFileRemoveTypedRequest,type)==12,"Typed file remove kind");
static_assert(sizeof(GtosFileStatRequest)==20,"File stat ABI");
static_assert(sizeof(GtosFileRenameRequest)==20,"File rename ABI");
static_assert(sizeof(GtosFileInfoRequest)==16,"File info request ABI");
static_assert(sizeof(GtosFileInfo)==GTOS_FILE_INFO_BYTES,"File info ABI");
#endif
#endif
