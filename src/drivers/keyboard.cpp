#include <drivers/keyboard.h>
using namespace gtos::hardwarecommunication;
using namespace gtos::drivers;
KeyboardEventHandler::KeyboardEventHandler() {}
void KeyboardEventHandler::OnKeyDown(char) {}
void KeyboardEventHandler::OnKeyUp(char) {}
KeyboardDriver::KeyboardDriver(InterruptsManager *manager, KeyboardEventHandler *h)
    : InterruptHandler(manager, 0x21), dataport(0x60), commandport(0x64), handler(h) {}
KeyboardDriver::~KeyboardDriver() {}
void KeyboardDriver::Activate() {
    if (commandport.Read() == 0xFF) return; // No i8042 on USB-only systems.
    for (uint32_t n = 0; n < 100000 && (commandport.Read() & 1); ++n)
        dataport.Read();
    for (uint32_t n = 0; n < 100000 && (commandport.Read() & 2); ++n) {
    }
    commandport.Write(0xAE);
    for (uint32_t n = 0; n < 100000 && (commandport.Read() & 2); ++n) {
    }
    commandport.Write(0x20);
    for (uint32_t n = 0; n < 100000 && !(commandport.Read() & 1); ++n) {
    }
    uint8_t status = (dataport.Read() | 1) & ~0x10;
    commandport.Write(0x60);
    for (uint32_t n = 0; n < 100000 && (commandport.Read() & 2); ++n) {
    }
    dataport.Write(status);
    for (uint32_t n = 0; n < 100000 && (commandport.Read() & 2); ++n) {
    }
    dataport.Write(0xF4);
    for (uint32_t n = 0; n < 100000 && !(commandport.Read() & 1); ++n) {
    }
    if (commandport.Read() & 1)
        dataport.Read();
}
uint32_t KeyboardDriver::HandlerInterrupt(uint32_t esp) {
    // A pending interrupt can outlive its data. Leave auxiliary bytes for the mouse.
    const uint8_t status = commandport.Read();
    if ((status & 0x21) != 0x01)
        return esp;
    uint8_t key;
    bool down;
    const uint8_t before = keymap.Modifiers();
    const bool translated = keymap.Feed(dataport.Read(), key, down);
    if (!handler)
        return esp;
    const uint8_t modifiers = keymap.Modifiers();
    if (before != modifiers) {
        handler->OnKeyModifiers(modifiers);
    }
    if (translated && down)
        handler->OnKeyDown((char)key);
    else if (translated)
        handler->OnKeyUp((char)key);
    return esp;
}
