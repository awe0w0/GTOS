#ifndef GTOS_DRIVERS_USB_HID_H
#define GTOS_DRIVERS_USB_HID_H

#include <common/types.h>

namespace gtos {
namespace drivers {

struct BootEndpoint {
    uint8_t interface, protocol, dci, interval;
    uint16_t packet;
};

// Walk the actual descriptor lengths. Receivers commonly expose both devices,
// plus vendor/media interfaces which must not be read as boot reports.
inline unsigned BootEndpoints(const uint8_t *data, unsigned length, BootEndpoint *out, unsigned capacity) {
    if (length < 9 || data[0] != 9 || data[1] != 2 || !data[5] ||
        length != (unsigned)(data[2] | (data[3] << 8)))
        return 0;
    unsigned count = 0;
    uint8_t interface = 0, protocol = 0;
    for (unsigned pos = 9; pos < length;) {
        const uint8_t *d = data + pos;
        if (length - pos < 2 || d[0] < 2 || d[0] > length - pos)
            return 0;
        if (d[1] == 4) {
            if (d[0] < 9) return 0;
            interface = d[2];
            protocol = !d[3] && d[5] == 3 && d[6] == 1 ? d[7] : 0;
        } else if (d[1] == 5 && (protocol == 1 || protocol == 2)) {
            if (d[0] < 7) return 0;
            uint16_t packet = d[4] | (d[5] << 8);
            if ((d[2] & 0xF0) == 0x80 && (d[2] & 15) && (d[3] & 3) == 3 &&
                packet >= (protocol == 1 ? 8 : 3) && packet <= 1024 && d[6] && count < capacity) {
                uint8_t dci = (d[2] & 15) * 2 + 1;
                for (unsigned i = 0; i < count; ++i)
                    if (out[i].dci == dci || out[i].interface == interface) return 0;
                out[count++] = {interface, protocol, dci, d[6], packet};
                protocol = 0;
            }
        }
        pos += d[0];
    }
    return count;
}

// Set 1 with bit 7 denoting the E0 prefix. Use the existing desktop keymap.
inline uint8_t HidScan(uint8_t usage) {
    static const uint8_t table[] = {
        0,0,0,0, 30,48,46,32,18,33,34,35,23,36,37,38,50,49,24,25,16,19,31,20,22,47,17,45,21,44,
        2,3,4,5,6,7,8,9,10,11, 28,1,14,15,57,12,13,26,27,43,43,39,40,41,51,52,53,58,
        59,60,61,62,63,64,65,66,67,68,87,88, 0,0,0,0xD2,0xC7,0xC9,0xD3,0xCF,0xD1,
        0xCD,0xCB,0xD0,0xC8, 0,0,55,74,78,0x9C,2,3,4,5,6,7,8,9,10,11,52
    };
    static const uint8_t modifiers[] = {29,42,56,0,0x9D,54,0xB8,0};
    if (usage >= 224 && usage < 232) return modifiers[usage - 224];
    return usage < sizeof(table) ? table[usage] : 0;
}

struct BootReport {
    uint8_t keys[6], modifiers, buttons;

    static bool Has(const uint8_t *keys, uint8_t key, unsigned length = 6) {
        for (unsigned i = 0; i < length; ++i)
            if (keys[i] == key) return true;
        return false;
    }

    template<class Sink>
    void Receive(unsigned protocol, const uint8_t *data, unsigned bytes, Sink &sink) {
        if (protocol == 2 && bytes >= 3) {
            if (data[1] || data[2]) sink.Move((int8_t)data[1], (int8_t)data[2]);
            for (unsigned i = 0; i < 3; ++i)
                if ((buttons ^ data[0]) & (1 << i))
                    sink.Button(i + 1, data[0] & (1 << i));
            buttons = data[0] & 7;
        }
        if (protocol != 1 || bytes < 8) return;
        const uint8_t *next = data + 2;
        for (unsigned i = 0; i < 6; ++i)
            if (next[i] && next[i] <= 3) return; // Rollover, not six releases.
        for (unsigned i = 0; i < 6; ++i)
            if (keys[i] && !Has(next, keys[i]) && !Has(keys, keys[i], i))
                sink.Key(keys[i], false);
        for (unsigned i = 0; i < 8; ++i)
            if ((data[0] ^ modifiers) & (1 << i))
                sink.Key(224 + i, data[0] & (1 << i));
        modifiers = data[0];
        for (unsigned i = 0; i < 6; ++i)
            if (next[i] && !Has(keys, next[i]) && !Has(next, next[i], i))
                sink.Key(next[i], true);
        for (unsigned i = 0; i < 6; ++i) keys[i] = next[i];
    }
};

} // namespace drivers
} // namespace gtos
#endif
