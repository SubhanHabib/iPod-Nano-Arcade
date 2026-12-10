/* NanoOS: Mupen64Plus gfx-plugin calls for rokuyon's software RDP (GPL-3.0). */
#include "rdp.h"
extern "C" {
void nano_rdp_reset(void) { RDP::reset(); }
/* dpc: Mupen's DPC registers (0 start, 1 end, 2 current, 3 status).
 * Runs the commands from current to end, then current = end. */
void nano_rdp_run(uint32_t *dpc) {
    RDP::write(3, (dpc[3] & 1) ? 2 : 1);  /* commands from DMEM (XBUS) or RDRAM */
    RDP::write(0, dpc[2]);
    RDP::write(1, dpc[1]);
    dpc[2] = dpc[1];
}
}
