#ifndef GTOS_DRIVERS_XHCI_H
#define GTOS_DRIVERS_XHCI_H
#include <drivers/keyboard.h>
#include <drivers/mouse.h>
#include <hardwarecommunication/pci.h>
#include <memory/paging.h>

namespace gtos {
namespace drivers {
namespace usb {

const unsigned MaxControllers = 8;
unsigned Discover(hardwarecommunication::PeripheralComponentInterconnectController &pci,
                  memory::PagingDeviceRange *ranges, unsigned existing, bool pae);
void Start(hardwarecommunication::PeripheralComponentInterconnectController &pci,
           memory::PhysicalMemoryManager &frames, uint32_t (*ticks)(),
           KeyboardEventHandler *keyboard, MouseEventHandler *mouse);
void Poll();

} // namespace usb
} // namespace drivers
} // namespace gtos
#endif
