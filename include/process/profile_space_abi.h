#ifndef GTOS_PROCESS_PROFILE_SPACE_ABI_H
#define GTOS_PROCESS_PROFILE_SPACE_ABI_H

// IA32 int 0x80. Only the split writable browser profile exposes space.
// The path includes a final NUL. It can name a directory not yet created.
#define GTOS_SYS_PROFILE_SPACE 0x479cU
#define GTOS_PROFILE_SPACE_VERSION 1U
#define GTOS_PROFILE_PATH_LIMIT 512U

typedef struct GtosProfileSpaceRequest {
    unsigned version,path,path_bytes,result,result_bytes;
} GtosProfileSpaceRequest;
typedef struct GtosProfileSpace {
    unsigned version,block_bytes,total_blocks,available_blocks;
} GtosProfileSpace;

#if defined(__cplusplus)
static_assert(sizeof(GtosProfileSpaceRequest)==20,"Profile space request ABI");
static_assert(sizeof(GtosProfileSpace)==16,"Profile space result ABI");
#endif
#endif
