#include <drivers/usb_hid.h>
#include <drivers/keymap.h>

using namespace gtos::drivers;
#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

struct Capture {
    Set1Keymap keys;
    unsigned down, up, modifiers, clicks, releases, button;
    int x, y;
    uint8_t last;
    void Move(int8_t dx, int8_t dy) { x += dx; y += dy; }
    void Button(unsigned id, bool pressed) {
        button = id;
        ++(pressed ? clicks : releases);
    }
    void Key(uint8_t usage, bool pressed) {
        uint8_t code = HidScan(usage), ch;
        bool make;
        if (code & 128) keys.Feed(0xE0, ch, make);
        if (keys.Feed((code & 127) | (pressed ? 0 : 128), ch, make)) {
            ++(make ? down : up);
            last = ch;
        }
        modifiers = keys.Modifiers();
    }
};

int main() {
    // Composite receiver. Skip HID descriptors, OUT, and non-boot interfaces.
    uint8_t descriptor[] = {
        9,2,0,0,3,1,0,128,20,
        9,4,0,0,2,3,1,2,0, 9,33,17,1,0,1,34,60,0,
        7,5,1,3,8,0,1, 7,5,129,3,8,0,1,
        9,4,1,0,1,3,1,1,0, 7,5,130,3,16,0,10,
        9,4,2,0,1,3,0,1,0, 7,5,131,3,8,0,1
    };
    BootEndpoint out[2] = {};
    const unsigned n = sizeof(descriptor);
    descriptor[2] = n;
    CHECK(BootEndpoints(descriptor, n, out, 2) == 2);
    CHECK(out[0].dci == 3 && out[0].protocol == 2 && out[0].interface == 0);
    CHECK(out[1].dci == 5 && out[1].protocol == 1 && out[1].packet == 16);
    descriptor[16] = 1;
    descriptor[48] = 2;
    CHECK(BootEndpoints(descriptor, n, out, 2) == 2);
    CHECK(out[0].protocol == 1 && out[1].protocol == 2);
    CHECK(BootEndpoints(descriptor, n, out, 1) == 1);
    CHECK(!BootEndpoints(descriptor, n, out, 0));
    for (unsigned i = 0; i < n; ++i) CHECK(!BootEndpoints(descriptor, i, out, 2));
    descriptor[52] = 129;
    CHECK(!BootEndpoints(descriptor, n, out, 2)); // Duplicate endpoint.
    descriptor[52] = 130;
    descriptor[50] = 0;
    CHECK(!BootEndpoints(descriptor, n, out, 2));
    descriptor[50] = 31;
    CHECK(!BootEndpoints(descriptor, n, out, 2));

    Capture capture = {};
    BootReport report = {};
    uint8_t keys[8] = {2,0,16,16};
    report.Receive(1, keys, 7, capture);
    CHECK(!capture.down && !capture.modifiers);
    report.Receive(1, keys, 8, capture);
    CHECK(capture.down == 1 && capture.last == 'M' && capture.modifiers == KeyShift);
    report.Receive(1, keys, 8, capture);
    keys[2] = 1;
    report.Receive(1, keys, 8, capture);
    CHECK(capture.down == 1 && capture.up == 0);
    uint8_t clear[8] = {};
    report.Receive(1, clear, 8, capture);
    CHECK(capture.up == 1 && !capture.modifiers && capture.last == 'M');
    keys[0] = keys[3] = 0;
    keys[2] = 80;
    report.Receive(1, keys, 8, capture);
    CHECK(capture.last == 0x81);
    report.Receive(1, clear, 8, capture);
    CHECK(capture.up == 2 && HidScan(255) == 0);
    uint8_t mouse[4] = {2,251,30,1};
    report.Receive(2, mouse, 2, capture);
    CHECK(!capture.clicks && !capture.y);
    report.Receive(2, mouse, 4, capture);
    report.Receive(2, mouse, 3, capture);
    CHECK(capture.x == -10 && capture.y == 60 && capture.clicks == 1 && capture.button == 2);
    report.Receive(2, clear, 3, capture);
    CHECK(capture.releases == 1 && capture.button == 2);
    return 0;
}
