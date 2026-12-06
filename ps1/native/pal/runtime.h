#pragma once
#include <stdint.h>
struct psxRegisters;
typedef void (*nano_page_op)(struct psxRegisters *, uint32_t);
struct nano_page_api { const nano_page_op *basic, *special; uint32_t wait_pc; };
typedef unsigned (*nano_page_fn)(struct psxRegisters *, const struct nano_page_api *, const uint32_t *, unsigned);
extern int nano_pages_active;
extern unsigned nano_pages_hits, nano_pages_fallback, nano_pages_loads;
int nano_page_in_use(unsigned page);
void nano_pages_open(void);
void nano_pages_close(void);
nano_page_fn nano_page_at(unsigned page);
