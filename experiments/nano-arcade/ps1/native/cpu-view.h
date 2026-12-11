#ifndef NANO_NATIVE_CPU_VIEW_H
#define NANO_NATIVE_CPU_VIEW_H
#include <stdint.h>
/* Version 1 of the Nano PS1 block interface. These offsets are also asserted
 * when building the emulator against its pinned PCSX revision. */
typedef uint8_t u8;
typedef int8_t s8;
typedef int16_t s16;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
typedef struct psxRegisters {
  struct {
    u32 r[34];
  } GPR;
  uint8_t coprocessors[384];
  u32 pc, code, cycle;
  uint8_t event_state[268];
  u32 subCycle, subCycleStep;
  uint32_t biuReg;
  uint8_t stop, branchSeen, branching;
  u8 dloadSel, dloadReg[2], reserved[2];
  u32 dloadVal[2];
  uint8_t memory_state[28];
  const uintptr_t *read_map, *write_map;
} psxRegisters;

static inline int psxm_(u8 **out, const psxRegisters *r, u32 address,
                        int write) {
  const uintptr_t *map = write ? r->write_map : r->read_map;
  uintptr_t base = map[address >> 19];
  if (base == UINTPTR_MAX)
    return 0;
  *out = (u8 *)(base + address);
  return 1;
}
#endif
