// Standalone x64 EFI application. The embedded kernel and modules are copied
// to owned low pages; no firmware pointer is dereferenced after the handoff.
#include "efi.h"
#include "payload.h"

static Guid graphicsId = {0x9042a9de, 0x23dc, 0x4a38, {0x96,0xfb,0x7a,0xde,0xd0,0x80,0x51,0x6a}};
static Guid acpi2 = {0x8868e871, 0xe4f1, 0x11d3, {0xbc,0x22,0,0x80,0xc7,0x3c,0x88,0x81}};
static Guid acpi1 = {0xeb9d2d30, 0x2d88, 0x11d3, {0x9a,0x16,0,0x90,0x27,0x3f,0xc1,0x4d}};
static System *system;
static Services *bs;
static uint8_t *tags;
static uint32_t used;
static uint8_t mapBuffer[256 * 1024];
#ifdef GTOS_TEST_HIGH_SURFACE
static Address sink, sinkEnd;
#endif
extern const uint8_t bridge[], bridge_end[];

void *memcpy(void *out, const void *in, size_t n) {
    for (size_t i=0; i<n; i++) ((uint8_t *)out)[i] = ((const uint8_t *)in)[i];
    return out;
}
void *memset(void *out, int c, size_t n) {
    for (size_t i=0; i<n; i++) ((uint8_t *)out)[i] = (uint8_t)c;
    return out;
}
static void debug(const char *msg) {
    while (*msg) __asm__ volatile("outb %0,$0xe9" :: "a"(*msg++));
}
static void print(const char *msg) {
    wchar_t line[128];
    size_t i = 0;
    debug(msg);
    while (*msg && i < 127) line[i++] = *msg++;
    line[i] = 0;
    if (system->output) system->output->print(system->output, line);
}
static void hex(uint64_t n) {
    char buf[17];
    for (int i=15; i>=0; --i, n>>=4) buf[i] = "0123456789ABCDEF"[n & 15];
    buf[16] = 0;
    print(buf);
}
static Status refuse(const char *reason) {
    print("GTOS EFI STOP: ");
    print(reason);
    print("\r\n");
    bs->stall(15000000);
    return 0x8000000000000001ULL;
}

// Keep the 32-bit user arena (1-3 GiB) free of identity mappings.
static void *low(size_t size, uint32_t type) {
    Address address = 0x3fffffff;
    if (bs->allocate(1, type, (size+4095)/4096, &address)) return 0;
    return (void *)address;
}
static void *tag(uint32_t type, uint32_t payload) {
    uint32_t size = payload + 8, aligned = (size+7)&~7u;
    if (payload > 65528 || aligned > 65536-used) return 0;
    uint32_t *header = (uint32_t *)(tags+used);
    used += aligned;
    memset(header, 0, aligned);
    header[0] = type;
    header[1] = size;
    return header+2;
}
static int addAcpi(Guid id, uint32_t type) {
    for (size_t i=0; i<system->count; ++i) {
        Config *c = system->tables+i;
        size_t k = 0;
        while (k<16 && ((uint8_t *)&id)[k]==((uint8_t *)&c->id)[k]) ++k;
        if (k!=16 || !c->table) continue;
        uint32_t size = type==15 ? ((uint32_t *)c->table)[5] : 20;
        if (size > 4096 || (type==15 && size<36)) continue;
        void *dest = tag(type, size);
        if (!dest) return 0;
        memcpy(dest, c->table, size);
        return 1;
    }
    return 0;
}

typedef struct {
    uint64_t address;
    uint32_t pitch, width, height;
    uint8_t depth, type, pad[2], colors[6];
} Screen;

static int describe(Mode *m, Screen *s) {
    if (m->width<640 || m->height<480 || m->width>1920 || m->height>1080 ||
        m->stride<m->width || m->stride>4096 || m->format>2) return 0;
    uint32_t usedBits = 0;
    for (int i=0; i<3; ++i) {
        uint32_t mask = m->format==2 ? m->masks[i] : 255u << (8*(m->format ? 2-i : i));
        if (!mask || (mask & usedBits)) return 0;
        usedBits |= mask;
        uint8_t shift = 0, bits = 0;
        while (!(mask & 1)) { ++shift; mask >>= 1; }
        while (mask & 1) { ++bits; mask >>= 1; }
        if (mask || bits>8) return 0;
        s->colors[2*i] = shift;
        s->colors[2*i+1] = bits;
    }
    s->pitch = m->stride*4;
    s->width = m->width;
    s->height = m->height;
    s->depth = 32;
    s->type = 1;
    return 1;
}

static int selectMode(Graphics *g, Screen *s) {
    if (!g || !g->mode || !g->mode->count || g->mode->count>1024) return 0;
    static uint32_t ranked[1024];
    for (uint32_t i=0; i<g->mode->count; ++i) {
        Mode *m = 0;
        size_t bytes = 0;
        ranked[i] = 0;
        if (g->query(g,i,&bytes,&m) || !m) continue;
        if (bytes>=sizeof(Mode) && describe(m,s))
            ranked[i] = m->width*m->height*2+(i==g->mode->current);
        bs->freePool(m);
    }
    for (;;) {
        uint32_t best = 0;
        for (uint32_t i=1; i<g->mode->count; ++i)
            if (ranked[i]>ranked[best]) best = i;
        if (!ranked[best]) return 0;
        ranked[best] = 0;
        if (best!=g->mode->current && g->set(g,best)) continue;
        Output *o = g->mode;
        if (!o->info || o->size<sizeof(Mode) || !describe(o->info,s)) continue;
        s->address = o->base;
        print("GTOS EFI GOP base="); hex(o->base);
        print(" pitch="); hex(s->pitch);
        print(" width="); hex(s->width);
        print(" height="); hex(s->height);
        print(" format="); hex(o->info->format); print("\r\n");
        uint32_t size = s->pitch*s->height;
        if (!o->base || (o->base&3) || size>o->bytes || o->base>UINT64_MAX-size) continue;
        if (o->base<0x100000000ULL && o->base+size>0x100000000ULL) continue;
        return 1;
    }
}
static int graphics(Screen *s) {
    Graphics *g = 0;
    // Prefer the display that actually showed the firmware UI (multi-GPU).
    if (!bs->protocol(system->stdoutHandle,&graphicsId,(void **)&g) && selectMode(g,s)) return 1;
    Handle *handles = 0;
    size_t count = 0;
    if (bs->handles(2,&graphicsId,0,&count,&handles)) return 0;
    int found = 0;
    for (size_t i=0; i<count && !found; ++i)
        if (!bs->protocol(handles[i],&graphicsId,(void **)&g)) found = selectMode(g,s);
    bs->freePool(handles);
    return found;
}

// Keep ACPI ranges distinct, coalesce adjacent EFI regions and reserve the
// native virtual arena. Never mark runtime pages as conventional memory.
typedef struct { uint64_t base, size; uint32_t type, reserved; } Range;
static int addRange(Range *ranges, unsigned *count, uint64_t base, uint64_t end, uint32_t type) {
    if (base>=end) return 1;
    if (*count) {
        Range *last = ranges+*count-1;
        if (last->type==type && last->base+last->size==base) {
            last->size += end-base;
            return 1;
        }
    }
    if (*count>=256) return 0;
    ranges[(*count)++] = (Range){base,end-base,type,0};
    return 1;
}
static int memoryMap(size_t bytes, size_t stride) {
    if (stride<sizeof(Descriptor) || bytes%stride || !bytes) return 0;
    uint32_t *header = tag(6,8+256*sizeof(Range));
    if (!header) return 0;
    header[0] = sizeof(Range);
    Range *ranges = (Range *)(header+2);
    unsigned n = 0;
    for (size_t off=0; off<bytes; off+=stride) {
        Descriptor *d = (Descriptor *)(mapBuffer+off);
        if (d->pages > ((UINT64_MAX-d->base)>>12)) return 0;
        uint64_t end = d->base+(d->pages<<12);
        uint32_t t = d->type;
#ifdef GTOS_TEST_HIGH_SURFACE
        // AllocatePages can coalesce the allocation with adjacent loader data.
        if (d->base<=sink && end>=sinkEnd && t==2) {
            if (!addRange(ranges,&n,d->base,sink,1) ||
                !addRange(ranges,&n,sink,sinkEnd,2) ||
                !addRange(ranges,&n,sinkEnd,end,1)) return 0;
            continue;
        }
#endif
        uint32_t kind = t==9 ? 3 : t==10 ? 4 : t==8 ? 5 : 2;
        if (((t>=1 && t<=4) || t==7) && !(d->attributes>>63)) {
            // The kernel maps low allocatable RAM 1:1 in every process.
            const uint64_t a=0x40000000, b=0xc0000000;
            if (!addRange(ranges,&n,d->base,end<a ? end : a,1) ||
                !addRange(ranges,&n,d->base>a ? d->base : a,end<b ? end : b,2) ||
                !addRange(ranges,&n,d->base>b ? d->base : b,end,1)) return 0;
        } else if (!addRange(ranges,&n,d->base,end,kind)) return 0;
    }
    used -= (256-n)*sizeof(Range);
    header[-1] = 16+n*sizeof(Range);
    if (!n || !tag(0,0)) return 0;
    *(uint32_t *)tags = used;
    return 1;
}

Status efi_main(Handle image, System *st) {
    system = st;
    bs = st->boot;
    print("GTOS EFI E10 native x64\r\n");
    if (bs->watchdog(0,0,0,0)) return refuse("watchdog");
    // Reserve the entire linked span before copying any segment, including BSS.
    Address kernel = KERNEL_BASE;
    if (bs->allocate(2,2,KERNEL_PAGES,&kernel)) return refuse("kernel physical span busy");
    memset((void *)kernel,0,KERNEL_PAGES*4096);
    for (size_t i=0; i<sizeof(segments)/sizeof(*segments); ++i) {
        Segment p = segments[i];
        memcpy((void *)(Address)p.address,kernel_data+p.offset,p.bytes);
    }
    tags = low(65536,2);
    uint8_t *stub = low(4096,1), *stack = low(16384,2);
    size_t stubSize = (size_t)bridge_end-(size_t)bridge;
    if (!tags || !stub || !stack || stubSize>4096) return refuse("handoff low memory");
    memcpy(stub,bridge,stubSize);
    memset(tags,0,65536);
    used = 8;
    memcpy(tag(1,sizeof(options)),options,sizeof(options));
    *(uint64_t *)tag(12,8) = (Address)st;
    if (!addAcpi(acpi2,15) && !addAcpi(acpi1,14)) print("GTOS EFI no ACPI root\r\n");
    for (unsigned i=0; i<4; ++i) {
        void *module = low(modules[i].bytes,2);
        if (!module) return refuse("module low memory");
        memcpy(module,modules[i].data,modules[i].bytes);
        uint32_t *p = tag(3,9);
        p[0] = (uint32_t)(Address)module;
        p[1] = p[0]+modules[i].bytes;
    }
    print("GTOS EFI E20 kernel + 4 modules\r\n");
    Screen *screen = tag(8,30);
    if (!graphics(screen)) return refuse("no direct RGB GOP in 640x480..1920x1080");
#ifdef GTOS_TEST_HIGH_SURFACE
    // Test-only sink, never part of Live. Reserve actual pages as non-RAM
    // in the handoff and let QMP read their pixels, not the low GOP.
    sink = 0x180000000ULL;
    size_t pages = (screen->pitch*screen->height+4095)/4096;
    if (bs->allocate(2,2,pages,&sink))
        return refuse("no reserved high test surface");
    sinkEnd = sink + pages*4096;
    screen->address = sink;
    print("GTOS EFI TEST HIGH SURFACE "); hex(sink); print("\r\n");
#endif
    print("GTOS EFI E30 handoff to ELF32 entry="); hex(KERNEL_ENTRY); print("\r\n");
#ifdef GTOS_EFI_DIAGNOSTIC
    // Keep GOP and handoff details visible even if early kernel setup fails.
    print("Photograph this screen. Starting GTOS in 6 seconds.\r\n");
    bs->stall(6000000);
#endif
    const uint32_t prefix = used;
    for (unsigned attempt=0; attempt<4; ++attempt) {
        size_t bytes = sizeof(mapBuffer), key, stride;
        uint32_t version;
        used = prefix;
        if (bs->map(&bytes,mapBuffer,&key,&stride,&version) || !memoryMap(bytes,stride)) {
            if (!attempt) return refuse("EFI memory map not representable");
            break;
        }
        Status status = bs->exitBoot(image,key);
        if (!status) {
            __asm__ volatile("cli" ::: "memory");
            debug("GTOS EFI E40 services exited\n");
            ((void (*)(uint32_t,void *,void *))stub)(KERNEL_ENTRY,tags,stack+16384);
            __builtin_unreachable();
        }
        // Firmware may be partially shut down. Only GetMemoryMap + Exit are legal.
        if (status!=0x8000000000000002ULL) break;
    }
    debug("GTOS EFI STOP ExitBootServices\n");
    for (;;) __asm__ volatile("cli; hlt");
}
