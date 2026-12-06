#pragma once
#include "../cpu-view.h"
typedef void (*page_op)(psxRegisters *, u32);
struct page_api { const page_op *basic, *special; u32 wait_pc; };
static inline void prepare(psxRegisters *r, u32 word) {
    u32 c = r->subCycle + r->subCycleStep;
    r->cycle += c >> 16;
    r->subCycle = c & 0xffff;
    unsigned sel = r->dloadSel, dst = r->dloadReg[sel];
    if (dst) {
        r->GPR.r[dst] = r->dloadVal[sel];
        r->dloadReg[sel] = 0;
        r->dloadVal[sel] = 0;
    }
    r->dloadSel ^= 1;
    r->pc += 4;
    r->code = word;
}
static inline void assign(psxRegisters *r, unsigned dest, u32 value) {
    unsigned sel = r->dloadSel;
    if (r->dloadReg[sel] == dest) {
        r->dloadReg[sel] = 0;
        r->dloadVal[sel] = 0;
    }
    r->GPR.r[dest] = value;
}
