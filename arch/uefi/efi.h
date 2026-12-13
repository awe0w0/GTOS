// Only the x64 UEFI interfaces used before ExitBootServices. Clang's
// x86_64-windows target supplies the EFI calling convention and 16-bit wchar_t.
#pragma once
#include <stdint.h>
#include <stddef.h>

typedef uint64_t Status;
typedef uint64_t Address;
typedef void *Handle;
typedef struct { uint32_t a; uint16_t b, c; uint8_t d[8]; } Guid;
typedef struct { Guid id; void *table; } Config;
typedef struct {
    uint32_t type, pad;
    Address base, virtualBase;
    uint64_t pages, attributes;
} Descriptor;

typedef struct {
    uint32_t version, width, height, format;
    uint32_t masks[4], stride;
} Mode;
typedef struct {
    uint32_t count, current;
    Mode *info;
    size_t size;
    Address base;
    size_t bytes;
} Output;
typedef struct Graphics Graphics;
struct Graphics {
    Status (*query)(Graphics *, uint32_t, size_t *, Mode **);
    Status (*set)(Graphics *, uint32_t);
    void *blt;
    Output *mode;
};
typedef struct Text Text;
struct Text {
    void *reset;
    Status (*print)(Text *, const wchar_t *);
};
typedef struct {
    uint64_t header[3];
    void *tpl[2];
    Status (*allocate)(uint32_t, uint32_t, size_t, Address *);
    Status (*release)(Address, size_t);
    Status (*map)(size_t *, void *, size_t *, size_t *, uint32_t *);
    void *allocatePool;
    Status (*freePool)(void *);
    void *eventsAndProtocols[9];
    Status (*protocol)(Handle, Guid *, void **);
    void *reservedToUnload[9];
    Status (*exitBoot)(Handle, size_t);
    void *monotonic;
    Status (*stall)(size_t);
    Status (*watchdog)(size_t, uint64_t, size_t, void *);
    void *connectToProtocolsPerHandle[6];
    Status (*handles)(uint32_t, Guid *, void *, size_t *, Handle **);
} Services;
typedef struct {
    uint64_t header[3];
    void *vendor;
    uint32_t revision;
    Handle stdinHandle;
    void *input;
    Handle stdoutHandle;
    Text *output;
    Handle stderrHandle;
    Text *error;
    void *runtime;
    Services *boot;
    size_t count;
    Config *tables;
} System;

_Static_assert(sizeof(void *) == 8 && offsetof(System, boot) == 96, "EFI x64");
_Static_assert(offsetof(Services, protocol) == 152, "HandleProtocol");
_Static_assert(offsetof(Services, exitBoot) == 232, "ExitBootServices");
_Static_assert(offsetof(Services, handles) == 312, "LocateHandleBuffer");
