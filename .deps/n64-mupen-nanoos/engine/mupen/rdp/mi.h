/* NanoOS: RDP interrupts go to Mupen64Plus's MI. */
#pragma once
extern "C" void nano_rdp_interrupt(int bit);
namespace MI { inline void setInterrupt(int bit) { nano_rdp_interrupt(bit); } }
