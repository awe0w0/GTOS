#include <drivers/keyboard.h>
using namespace gtos::drivers;
static int failures;
static void Check(bool ok) { if (!ok) ++failures; }
static uint8_t keyboardStatus, keyboardData;
static uint32_t keyboardDataReads;

namespace gtos { namespace hardwarecommunication {
Port::Port(uint16_t number) : portnumber(number) {}
Port::~Port() {}
Port8Bit::Port8Bit(uint16_t number) : Port(number) {}
Port8Bit::~Port8Bit() {}
void Port8Bit::Write(uint8_t) { Check(false); }
uint8_t Port8Bit::Read() {
    if (portnumber == 0x64) return keyboardStatus;
    Check(portnumber == 0x60);
    ++keyboardDataReads;
    return keyboardData;
}
InterruptHandler::InterruptHandler(InterruptsManager* manager, uint8_t number)
    : interruptNumber(number), interruptManager(manager) {}
InterruptHandler::~InterruptHandler() {}
uint32_t InterruptHandler::HandlerInterrupt(uint32_t esp) { return esp; }
} }

class KeyCapture : public KeyboardEventHandler {
public:
    unsigned presses = 0, releases = 0;
    char pressed = 0, released = 0;
    uint8_t modifiers = 0;
    void OnKeyDown(char key) override { pressed = key; ++presses; }
    void OnKeyUp(char key) override { released = key; ++releases; }
    void OnKeyModifiers(uint8_t value) override { modifiers = value; }
};

static void CheckKeyboardInterrupt() {
    KeyCapture capture;
    KeyboardDriver keyboard(nullptr, &capture);
    keyboardStatus = 0x1c; // Pending IRQ after the output buffer drained.
    keyboardData = 0x1e;
    Check(keyboard.HandlerInterrupt(0x1234) == 0x1234);
    Check(keyboardDataReads == 0 && capture.presses == 0);
    keyboardStatus = 0x3d; // The buffered byte belongs to the auxiliary port.
    keyboardData = 0x2a;
    keyboard.HandlerInterrupt(0x1234);
    Check(keyboardDataReads == 0 && capture.presses == 0 && capture.modifiers == 0);
    keyboardStatus = 0x1d;
    keyboardData = 0x1e;
    keyboard.HandlerInterrupt(0x1234);
    Check(keyboardDataReads == 1 && capture.presses == 1 && capture.pressed == 'a');
    keyboardData = 0x9e;
    keyboard.HandlerInterrupt(0x1234);
    Check(keyboardDataReads == 2 && capture.releases == 1 && capture.released == 'a');
}

static void Event(Set1Keymap& map,uint8_t scan,uint8_t expected,bool expectedDown) {
    uint8_t key; bool down;
    Check(map.Feed(scan,key,down)&&key==expected&&down==expectedDown);
}
static void Ignore(Set1Keymap& map,uint8_t scan) { uint8_t key;bool down;Check(!map.Feed(scan,key,down)); }
extern "C" int Main() {
    Set1Keymap m;
    Event(m,0x05,'4',true);Ignore(m,0x2A);Event(m,0x05,'4',true);
    Event(m,0x85,'4',false);Ignore(m,0xAA);Event(m,0x05,'4',true);Event(m,0x85,'4',false);
    Ignore(m,0x2A);Event(m,0x05,'$',true);Ignore(m,0xAA);Event(m,0x85,'$',false);
    Event(m,0x1A,'[',true);Ignore(m,0x36);Event(m,0x9A,'[',false);Ignore(m,0xB6);
    Ignore(m,0x3A);Ignore(m,0x3A);Ignore(m,0xBA);Event(m,0x1E,'A',true);Event(m,0x9E,'A',false);
    Ignore(m,0x2A);Event(m,0x1E,'a',true);Ignore(m,0xAA);Event(m,0x9E,'a',false);
    Ignore(m,0xE0);Event(m,0x4B,0x81,true);Event(m,0x4B,0x81,true);
    Ignore(m,0xE0);Event(m,0xCB,0x81,false);Event(m,0xCB,0x81,false);
    Ignore(m,0xE0);Event(m,0x1C,'\n',true);Ignore(m,0xE0);Event(m,0x9C,'\n',false);
    const uint8_t pause[]={0xE1,0x1D,0x45,0xE1,0x9D,0xC5};
    for(uint32_t i=0;i<6;++i)Ignore(m,pause[i]);
    Check(m.Modifiers() == KeyCapsLock);
    Ignore(m,0x3A);Ignore(m,0xBA);
    Ignore(m,0x1D);Check(m.Modifiers() == KeyControl);
    Ignore(m,0xE0);Ignore(m,0x1D);Ignore(m,0x9D);
    Check(m.Modifiers() == KeyControl);
    Ignore(m,0x2A);Check(m.Modifiers() == (KeyControl | KeyShift));
    Event(m,0x0F,'\t',true);Event(m,0x8F,'\t',false);
    Ignore(m,0xE0);Ignore(m,0x9D);Ignore(m,0xAA);
    Check(m.Modifiers() == 0);
    Ignore(m,0x38);Ignore(m,0xE0);Ignore(m,0x38);
    Ignore(m,0xB8);Check(m.Modifiers() == KeyAlt);
    Ignore(m,0xE0);Event(m,0x4B,0x81,true);
    Ignore(m,0xE0);Event(m,0xCB,0x81,false);
    Ignore(m,0xE0);Ignore(m,0xB8);Check(m.Modifiers() == 0);
    Event(m,0x3F,KeyF5,true);Event(m,0xBF,KeyF5,false);
    Ignore(m,0xE0);Event(m,0x51,KeyPageDown,true);
    Ignore(m,0xE0);Event(m,0xD1,KeyPageDown,false);
    Ignore(m,0xFA);Ignore(m,0xFE);Ignore(m,0x85);
    CheckKeyboardInterrupt();
    const char* text=failures?"FAIL keyboard identity tests\n":"PASS stable keyboard make/break identity and modifiers\n";
    uint32_t n=0;while(text[n])++n;
    { uint32_t written; asm volatile("int $0x80" : "=a"(written) : "0"(4),"b"(1),"c"(text),"d"(n) : "memory", "cc"); }
    return failures?1:0;
}
asm(".global _start\n_start:\n andl $-16,%esp\n call Main\n movl %eax,%ebx\n movl $1,%eax\n int $0x80\n");
