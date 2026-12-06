#include "cpu-view.h"
#include "pack.h"

static unsigned finish(psxRegisters *r, u32 pc, unsigned n, u32 code,
                       unsigned ready, u32 value, unsigned later,
                       u32 later_value) {
  uint64_t ticks = r->subCycle + (uint64_t)n * r->subCycleStep;
  r->cycle += ticks >> 16;
  r->subCycle = ticks & 65535;
  r->pc = pc + n * 4;
  r->code = code;
  r->dloadSel ^= n & 1;
  r->dloadReg[r->dloadSel] = ready;
  r->dloadVal[r->dloadSel] = value;
  r->dloadReg[r->dloadSel ^ 1] = later;
  r->dloadVal[r->dloadSel ^ 1] = later_value;
  return n;
}
