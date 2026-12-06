#ifndef NANO_NATIVE_PACK_H
#define NANO_NATIVE_PACK_H
#include <stdint.h>
#define NATIVE_SLOTS 512
struct psxRegisters;
struct nano_block {
  uint32_t address, instructions;
  const uint32_t *words;
  unsigned (*run)(struct psxRegisters *, const uint32_t *, uint32_t);
};
extern const struct nano_block *nano_native_table;
#endif
