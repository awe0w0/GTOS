#include <drivers/xhci.h>
#include <drivers/usb_hid.h>
#include <memory/criticalsection.h>

void printf(const char *);
void printfHex(uint8_t);
void printfHex16(uint16_t);
void printfHex32(uint32_t);

namespace gtos {
namespace drivers {
namespace usb {
namespace {

typedef hardwarecommunication::PeripheralComponentInterconnectController Pci;
const unsigned MaxSlots = 8, MaxInputs = 2, Page = 4096;
const unsigned RingEntries = 64, EventEntries = 256;
const uint32_t Cycle = 1, Interrupt = 1 << 5, In = 1 << 16;
const uint32_t PortPower = 1 << 9, PortReset = 1 << 4, ConnectChange = 1 << 17;
uint32_t (*clockTicks)();

void Delay(unsigned ticks) {
    uint32_t start = clockTicks();
    for (unsigned i = 0; i < 5000000 && clockTicks() - start < ticks; ++i)
        asm volatile("pause");
}

void Zero(uint32_t address, unsigned bytes) {
    volatile uint32_t *words = (volatile uint32_t *)address;
    for (unsigned i = 0; i < bytes / 4; ++i) words[i] = 0;
}

// All DMA pages are identity mapped, coherent, owned for the controller's
// lifetime and below 4 GiB. Publish the cycle bit last, including across links.
struct Trb {
    uint32_t lo, hi, status, control;
};

struct Ring {
    uint32_t base, cursor, cycle;

    void Reset(uint32_t address) {
        base = address;
        cursor = 0;
        cycle = Cycle;
        Zero(base, Page);
    }

    uint32_t Put(uint32_t lo, uint32_t hi, uint32_t status, uint32_t control) {
        uint32_t address = base + cursor * sizeof(Trb);
        volatile Trb *t = (volatile Trb *)address;
        t->lo = lo;
        t->hi = hi;
        t->status = status;
        asm volatile("" ::: "memory");
        t->control = control | cycle;
        if (++cursor == RingEntries - 1) {
            ++t;
            t->lo = base;
            t->hi = 0;
            t->status = 0;
            asm volatile("" ::: "memory");
            t->control = (6 << 10) | 2 | cycle; // Link TRB, toggle cycle.
            cursor = 0;
            cycle ^= Cycle;
        }
        return address;
    }
};

struct DesktopInput {
    KeyboardEventHandler *keyboard;
    MouseEventHandler *mouse;
    Set1Keymap keymap;
    uint8_t held[256], buttons[3];
    bool sawKey, sawMove, sawClick, sawUp;
    uint8_t repeating;
    uint32_t repeatAt;

    void Repeat(uint32_t now) {
        if (!repeating || (int32_t)(now - repeatAt) < 0) return;
        uint8_t scan = HidScan(repeating), key;
        bool down;
        if (scan & 128) keymap.Feed(0xE0, key, down);
        if (keymap.Feed(scan & 127, key, down) && down) keyboard->OnKeyDown((char)key);
        repeatAt = now + 4;
    }

    void Key(uint8_t usage, bool pressed) {
        uint8_t scan = HidScan(usage);
        if (!scan) return;
        if (pressed) {
            if (held[usage]++) return;
        } else {
            if (!held[usage] || --held[usage]) return;
            if (usage == repeating) repeating = 0;
        }
        uint8_t key, before = keymap.Modifiers();
        bool down;
        if (scan & 128) keymap.Feed(0xE0, key, down);
        bool translated = keymap.Feed((scan & 127) | (pressed ? 0 : 128), key, down);
        if (before != keymap.Modifiers()) keyboard->OnKeyModifiers(keymap.Modifiers());
        if (!translated) return;
        if (down) {
            if (usage == 42 || (usage >= 75 && usage <= 82) || (usage >= 4 && usage <= 39)) {
                repeating = usage;
                repeatAt = clockTicks() + 45;
            }
            keyboard->OnKeyDown((char)key);
            if (!sawKey) { sawKey = true; printf("USB KEY DOWN\n"); }
        } else keyboard->OnKeyUp((char)key);
    }

    void Move(int8_t x, int8_t y) {
        mouse->OnMouseMove(x, y);
        if (!sawMove) { sawMove = true; printf("USB MOUSE MOTION\n"); }
    }

    void Button(unsigned button, bool down) {
        uint8_t &count = buttons[button - 1];
        if (down) {
            if (count++) return;
        } else if (!count || --count) return;
        if (down) {
            mouse->OnMouseDown(button);
            if (!sawClick) { sawClick = true; printf("USB BUTTON DOWN\n"); }
        } else {
            mouse->OnMouseUp(button);
            if (!sawUp) { sawUp = true; printf("USB BUTTON UP\n"); }
        }
    }
} input;

struct Pipe {
    BootEndpoint endpoint;
    BootReport report;
    Ring ring;
    uint32_t pending[8];
    unsigned depth;

    void Queue(unsigned i) {
        uint32_t buffer = ring.base + 1024 + i * endpoint.packet;
        pending[i] = ring.Put(buffer, 0, endpoint.packet, (1 << 10) | Interrupt | 4);
    }
};

struct Device {
    unsigned port, count;
    Ring control;
    Pipe pipes[MaxInputs];
};

struct Controller {
    uint32_t mmio, bytes, op, doorbell, runtime, dma, context, slots, ports;
    uint32_t nextEvent, eventCycle;
    uint8_t bus, dev, fn;
    bool ready, connected[256], wrapped;
    uint8_t attempts[256];
    Ring commands;
    Device devices[MaxSlots + 1];

    uint32_t Read(unsigned offset) const { return *(volatile uint32_t *)(mmio + offset); }
    void Write(unsigned offset, uint32_t value) {
        asm volatile("" ::: "memory");
        *(volatile uint32_t *)(mmio + offset) = value;
    }
    void Pointer(unsigned offset, uint32_t value) {
        Write(offset, value);
        Write(offset + 4, 0);
    }
    bool Wait(unsigned offset, uint32_t mask, uint32_t value, unsigned ticks = 100) {
        uint32_t start = clockTicks();
        for (unsigned i = 0; i < 5000000 && clockTicks() - start < ticks; ++i) {
            if ((Read(offset) & mask) == value) return true;
            asm volatile("pause");
        }
        return false;
    }

    uint32_t SlotPage(unsigned slot) const {
        return dma + (5 + (slot - 1) * (2 + MaxInputs)) * Page;
    }

    bool Initialize(Pci &pci, memory::PhysicalMemoryManager &frames);
    void Stop();
    bool Event(Trb &event);
    void Report(const Trb &event);
    unsigned Complete(uint32_t address, unsigned slot = 0);
    unsigned Command(unsigned type, unsigned slot = 0, uint32_t parameter = 0) {
        uint32_t trb = commands.Put(parameter, 0, 0, (type << 10) | (slot << 24));
        Write(doorbell, 0);
        return Complete(trb);
    }
    bool Control(unsigned slot, uint8_t requestType, uint8_t request, uint16_t value,
                 uint16_t index, uint16_t length = 0);
    bool Configure(unsigned slot, unsigned port, unsigned speed);
    void Disconnect(unsigned slot);
    void Scan();
};

Controller hosts[MaxControllers];
unsigned hostCount;
uint32_t lastScan;

bool Controller::Initialize(Pci &pci, memory::PhysicalMemoryManager &frames) {
    uint16_t command = pci.Read(bus, dev, fn, 4);
    pci.Write(bus, dev, fn, 4, command | 2 | (1 << 10)); // MMIO, no legacy INTx.
    op = Read(0) & 255;
    uint32_t hcs1 = Read(4), hcs2 = Read(8), hcc = Read(16);
    slots = (hcs1 & 255) < MaxSlots ? hcs1 & 255 : MaxSlots;
    ports = hcs1 >> 24;
    context = (hcc & 4) ? 64 : 32;
    doorbell = Read(20) & ~3u;
    runtime = Read(24) & ~31u;
    if (!ports || !slots || op < 32 || op + 0x400 + ports * 16 > bytes ||
        !doorbell || doorbell > bytes - (slots + 1) * 4 || !runtime || runtime > bytes - 64)
        return false;
    unsigned ext = (hcc >> 16) * 4;
    for (unsigned n = 0; ext; ++n) {
        if (n >= 128 || ext > bytes - 8) return false;
        uint32_t cap = Read(ext);
        if ((cap & 255) == 1) {
            Write(ext, cap | (1 << 24)); // USBLEGSUP: request BIOS ownership.
            if (!Wait(ext, 1 << 16, 0)) return false;
            Write(ext + 4, 0); // No legacy USB SMIs.
        }
        uint32_t next = (cap >> 8) & 255;
        if (!next) break;
        ext += next * 4;
    }

    if (!Wait(op + 4, 1 << 11, 0)) return false;
    Write(op, 0);
    if (!Wait(op + 4, 1, 1)) return false;
    Write(op, 2);
    Delay(1);
    if (!Wait(op, 2, 0) || !Wait(op + 4, 1 << 11, 0) || !(Read(op + 8) & 1)) return false;
    unsigned scratch = ((hcs2 >> 21) & 31) * 32 + (hcs2 >> 27);
    unsigned fixed = 5 + slots * (2 + MaxInputs);
    if (scratch > 256 || !frames.allocateContiguous(fixed + scratch, dma)) return false;
    Zero(dma, (fixed + scratch) * Page);
    uint32_t *dcbaa = (uint32_t *)dma;
    if (scratch) {
        dcbaa[0] = dma + 1024;
        for (unsigned i = 0; i < scratch; ++i) dcbaa[256 + 2 * i] = dma + (fixed + i) * Page;
    }
    commands.Reset(dma + Page);
    nextEvent = 0;
    eventCycle = Cycle;
    uint32_t *erst = (uint32_t *)(dma + 512);
    erst[0] = dma + 2 * Page;
    erst[2] = EventEntries;
    Write(op + 0x38, slots);
    Pointer(op + 0x30, dma);
    Pointer(op + 0x18, commands.base | 1);
    Write(runtime + 0x28, 1);
    Pointer(runtime + 0x38, erst[0]);
    Pointer(runtime + 0x30, dma + 512);
    pci.Write(bus, dev, fn, 4, command | 6 | (1 << 10));
    Write(op, 1);
    if (!Wait(op + 4, 1, 0)) {
        Write(op, 0);
        pci.Write(bus, dev, fn, 4, (command | 2) & ~4u);
        return false;
    }
    for (unsigned port = 0; port < ports; ++port) {
        unsigned reg = op + 0x400 + port * 16;
        if (!(Read(reg) & PortPower)) Write(reg, PortPower);
    }
    return true;
}

bool Controller::Event(Trb &event) {
    volatile Trb *entry = (volatile Trb *)(dma + Page * 2) + nextEvent;
    uint32_t control = entry->control;
    if ((control & Cycle) != eventCycle) return false;
    asm volatile("" ::: "memory");
    event = {entry->lo, entry->hi, entry->status, control};
    if (++nextEvent == EventEntries) {
        nextEvent = 0;
        eventCycle ^= Cycle;
        if (!wrapped) { wrapped = true; printf("USB EVENT RING WRAP\n"); }
    }
    Pointer(runtime + 0x38, (dma + Page * 2 + nextEvent * sizeof(Trb)) | 8);
    return true;
}

void Controller::Report(const Trb &event) {
    unsigned slot = event.control >> 24, dci = (event.control >> 16) & 31;
    if (!slot || slot > slots || event.hi || dci < 3) return;
    Device &device = devices[slot];
    for (unsigned k = 0; k < device.count; ++k) {
        Pipe &pipe = device.pipes[k];
        if (pipe.endpoint.dci != dci) continue;
        for (unsigned i = 0; i < pipe.depth; ++i) {
            if (pipe.pending[i] != event.lo) continue;
            unsigned code = event.status >> 24, residual = event.status & 0xFFFFFF;
            unsigned size = pipe.endpoint.packet;
            if ((code != 1 && code != 13) || residual > size) return;
            const uint8_t *data = (const uint8_t *)(pipe.ring.base + 1024 + i * size);
            {
                memory::InterruptGuard guard;
                pipe.report.Receive(pipe.endpoint.protocol, data, size - residual, input);
            }
            pipe.Queue(i);
            Write(doorbell + slot * 4, dci);
            return;
        }
    }
}

// One synchronous command or control TD per controller. Keep other interrupt
// transfers moving while a second device is being enumerated.
unsigned Controller::Complete(uint32_t address, unsigned slot) {
    uint32_t start = clockTicks();
    for (unsigned i = 0; i < 5000000 && clockTicks() - start < 50; ++i) {
        Trb event;
        if (!Event(event)) { asm volatile("pause"); continue; }
        unsigned type = (event.control >> 10) & 63, code = event.status >> 24;
        if (type == 33 && !slot && event.lo == address && !event.hi)
            return code == 1 ? event.control >> 24 : 0;
        if (type != 32) continue;
        if (slot && (event.control >> 24) == slot && ((event.control >> 16) & 31) == 1) {
            if (code != 1 && code != 13) return 0;
            if (event.lo == address && !event.hi) return slot;
        } else Report(event);
    }
    // A timed out control transfer is quiesced by Disable Slot in Disconnect.
    // A timed out command can still own DMA pages. Never reuse those pages.
    if (!slot) Stop();
    printf(slot ? "USB CONTROL TIMEOUT\n" : "USB COMMAND TIMEOUT\n");
    return 0;
}

bool Controller::Control(unsigned slot, uint8_t requestType, uint8_t request, uint16_t value,
                         uint16_t index, uint16_t length) {
    if (length > Page) return false;
    Ring &ring = devices[slot].control;
    uint32_t buffer = dma + Page * 4;
    if (length) Zero(buffer, Page);
    ring.Put(requestType | (request << 8) | ((uint32_t)value << 16), index | ((uint32_t)length << 16),
             8, (2 << 10) | 64 | (length ? 3 << 16 : 0));
    if (length) ring.Put(buffer, 0, length, (3 << 10) | In);
    uint32_t status = ring.Put(0, 0, 0, (4 << 10) | Interrupt | (length ? 0 : In));
    Write(doorbell + slot * 4, 1);
    return Complete(status, slot) == slot;
}

bool Controller::Configure(unsigned slot, unsigned port, unsigned speed) {
    Device &device = devices[slot];
    device.port = port;
    device.count = 0;
    uint32_t output = SlotPage(slot), address = dma + Page * 3;
    uint32_t *ctx = (uint32_t *)address, *slotCtx = (uint32_t *)(address + context);
    uint32_t *ep0 = (uint32_t *)(address + 2 * context);
    Zero(output, Page);
    Zero(address, Page);
    device.control.Reset(output + Page);
    ((uint32_t *)dma)[2 * slot] = output;
    ctx[1] = 3;
    slotCtx[0] = (speed << 20) | (1 << 27);
    slotCtx[1] = port << 16;
    unsigned packet = speed >= 4 ? 512 : (speed == 3 ? 64 : 8);
    ep0[1] = (packet << 16) | (4 << 3) | (3 << 1);
    ep0[2] = device.control.base | 1;
    ep0[4] = 8;
    if (!Command(11, slot, address)) return false;
    Delay(1);
    const uint8_t *desc = (const uint8_t *)(dma + Page * 4);
    if (!Control(slot, 128, 6, 0x100, 0, 8) || desc[1] != 1) return false;
    if (speed == 1 && desc[7] != packet) {
        if (desc[7] != 16 && desc[7] != 32 && desc[7] != 64) return false;
        Zero(address, Page);
        ctx[1] = 2;
        for (unsigned i = 0; i < 5; ++i) ep0[i] = ((volatile uint32_t *)(output + context))[i];
        ep0[0] &= ~7u;
        ep0[1] = (ep0[1] & 65535) | (desc[7] << 16);
        if (!Command(13, slot, address)) return false;
    }
    if (!Control(slot, 128, 6, 0x100, 0, 18) || desc[0] < 18 || !desc[17]) return false;
    uint16_t vendor = desc[8] | (desc[9] << 8), product = desc[10] | (desc[11] << 8);
    if (!Control(slot, 128, 6, 0x200, 0, 9)) return false;
    unsigned length = desc[2] | (desc[3] << 8);
    if (length < 9 || !Control(slot, 128, 6, 0x200, 0, length)) return false;
    BootEndpoint endpoints[MaxInputs];
    unsigned count = BootEndpoints(desc, length, endpoints, MaxInputs);
    if (!count) return false;
    printf("USB HID "); printfHex16(vendor); printf(":"); printfHex16(product); printf("\n");
    if (!Control(slot, 0, 9, desc[5], 0)) return false;

    Zero(address, Page);
    ctx[1] = 1;
    unsigned highest = 1;
    for (unsigned i = 0; i < count; ++i) {
        const BootEndpoint &ep = endpoints[i];
        // Request the standard boot layout for each interface, not just #0.
        if (!Control(slot, 0x21, 11, 0, ep.interface)) {
            printf("USB BOOT PROTOCOL REJECTED IF "); printfHex(ep.interface); printf("\n");
            return false;
        }
        Pipe &pipe = device.pipes[i];
        pipe.endpoint = ep;
        pipe.report = {};
        pipe.ring.Reset(output + Page * (2 + i));
        unsigned interval = 3;
        if (speed >= 3) interval = ep.interval > 16 ? 15 : ep.interval - 1;
        else for (unsigned ms = ep.interval; ms > 1; ms >>= 1) ++interval;
        unsigned dci = ep.dci;
        if (dci > highest) highest = dci;
        ctx[1] |= 1u << dci;
        uint32_t *target = (uint32_t *)(address + context * (1 + dci));
        target[0] = interval << 16;
        target[1] = (ep.packet << 16) | (7 << 3) | (3 << 1);
        target[2] = pipe.ring.base | 1;
        target[4] = (ep.packet << 16) | ep.packet;
    }
    slotCtx[0] = (highest << 27) | (speed << 20);
    slotCtx[1] = port << 16;
    if (!Command(12, slot, address)) return false;
    device.count = count;
    for (unsigned i = 0; i < count; ++i) {
        Pipe &pipe = device.pipes[i];
        pipe.depth = 3072 / pipe.endpoint.packet;
        if (pipe.depth > 8) pipe.depth = 8;
        for (unsigned j = 0; j < pipe.depth; ++j) pipe.Queue(j);
        Write(doorbell + slot * 4, pipe.endpoint.dci);
        printf(pipe.endpoint.protocol == 1 ? "USB KEYBOARD " : "USB MOUSE ");
        printfHex16(vendor); printf(":"); printfHex16(product);
        printf(" PORT "); printfHex(port); printf("\n");
    }
    return true;
}

void Controller::Disconnect(unsigned slot) {
    Device &device = devices[slot];
    uint8_t release[8] = {};
    for (unsigned k = 0; k < device.count; ++k) {
        memory::InterruptGuard guard;
        Pipe &pipe = device.pipes[k];
        pipe.report.Receive(pipe.endpoint.protocol, release, sizeof(release), input);
    }
    device.count = 0;
    device.port = 0;
    if (!ready) return;
    if (Command(10, slot)) ((uint32_t *)dma)[slot * 2] = 0;
    else if (ready) Stop();
}

void Controller::Stop() {
    ready = false;
    Write(op, 0);
    for (unsigned s = 1; s <= slots; ++s)
        if (devices[s].count) Disconnect(s);
}

void Controller::Scan() {
    for (unsigned port = 1; ready && port <= ports; ++port) {
        unsigned reg = op + 0x400 + 16 * (port - 1);
        uint32_t status = Read(reg);
        if (connected[port] == bool(status & 1) && !(status & ConnectChange)) continue;
        if (status & ConnectChange) {
            Write(reg, PortPower | ConnectChange);
            attempts[port] = 0;
            if ((status & 1) && lastScan) Delay(11); // Debounce insertion before issuing port reset.
        }
        for (unsigned slot = 1; slot <= slots; ++slot)
            if (devices[slot].port == port) Disconnect(slot);
        connected[port] = status & 1;
        if (!connected[port] || !ready || ((status >> 10) & 15) >= 4) continue;
        { // USB 2.0 devices must be reset even if firmware left the port enabled.
            Write(reg, PortPower | PortReset);
            if (!Wait(reg, PortReset | 3, 3, 25)) {
                if (++attempts[port] < 3) connected[port] = false;
                printf("USB RESET FAILED PORT "); printfHex(port); printf("\n");
                continue;
            }
            Delay(2);
        }
        status = Read(reg);
        unsigned speed = (status >> 10) & 15;
        Write(reg, PortPower | (status & 0xFE0000));
        if (!speed || !(status & 1)) continue;
        unsigned slot = Command(9);
        if (!slot || slot > slots) continue;
        if (!Configure(slot, port, speed)) Disconnect(slot);
    }
}

} // namespace

unsigned Discover(Pci &pci, memory::PagingDeviceRange *ranges, unsigned existing, bool pae) {
    for (unsigned bus = 0; bus < 256; ++bus) {
        for (unsigned dev = 0; dev < 32; ++dev) {
            unsigned functions = 1;
            for (unsigned fn = 0; fn < functions; ++fn) {
                uint32_t id = pci.Read(bus, dev, fn, 0);
                if ((id & 65535) == 65535 || !(id & 65535)) continue;
                if (!fn && pci.DeviceHasFunctions(bus, dev)) functions = 8;
                unsigned type = pci.Read(bus, dev, fn, 8) >> 8;
                const char *label = type == 0x0C0330 ? "PCI XHCI " :
                    type >> 16 == 2 ? "PCI NET " : type >> 8 == 0x108 ? "PCI NVME " :
                    type >> 8 == 0x106 ? "PCI SATA " : type >> 16 == 3 ? "PCI VIDEO " : 0;
                if (!label) continue;
                printf(label); printfHex16(id); printf(":"); printfHex16(id >> 16); printf("\n");
                if (type != 0x0C0330 || hostCount >= MaxControllers) continue;
                uint64_t base;
                uint32_t bytes;
                auto descriptor = pci.GetDeviceDescriptor(bus, dev, fn);
                if (!pci.ProbeMemoryBar(descriptor, 0, base, bytes) || bytes < Page ||
                    bytes > 1024 * 1024 || (base >> 32 && !pae)) continue;
                bool conflict = false;
                for (unsigned i = 0; i < existing + hostCount; ++i)
                    if (base < ranges[i].address + ranges[i].length && ranges[i].address < base + bytes)
                        conflict = true;
                if (conflict) continue;
                Controller &hc = hosts[hostCount];
                hc.bus = bus;
                hc.dev = dev;
                hc.fn = fn;
                hc.bytes = bytes;
                ranges[existing + hostCount++] = {base, bytes, &hc.mmio};
            }
        }
    }
    return hostCount;
}

void Start(Pci &pci, memory::PhysicalMemoryManager &frames, uint32_t (*ticks)(),
           KeyboardEventHandler *keyboard, MouseEventHandler *mouse) {
    clockTicks = ticks;
    input.keyboard = keyboard;
    input.mouse = mouse;
    for (unsigned i = 0; i < hostCount; ++i) {
        Controller &hc = hosts[i];
        hc.ready = hc.mmio && hc.Initialize(pci, frames);
        printf(hc.ready ? "USB XHCI READY " : "USB XHCI UNAVAILABLE ");
        printfHex(hc.bus); printf(":"); printfHex(hc.dev); printf("."); printfHex(hc.fn); printf("\n");
    }
    Delay(12);
    for (unsigned i = 0; i < hostCount; ++i)
        if (hosts[i].ready) hosts[i].Scan();
    lastScan = ticks();
}

void Poll() {
    if (!hostCount || !clockTicks) return;
    uint32_t now = clockTicks();
    {
        memory::InterruptGuard guard;
        input.Repeat(now);
    }
    bool scan = now - lastScan >= 20;
    if (scan) lastScan = now;
    for (unsigned i = 0; i < hostCount; ++i) {
        Controller &hc = hosts[i];
        if (!hc.ready) continue;
        Trb event;
        for (unsigned n = 0; n < EventEntries && hc.Event(event); ++n)
            if (((event.control >> 10) & 63) == 32) hc.Report(event);
        if (scan) hc.Scan();
    }
}

} // namespace usb
} // namespace drivers
} // namespace gtos
