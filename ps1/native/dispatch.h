#include "pack.h"
#include <stddef.h>

_Static_assert(offsetof(psxRegisters, pc) == 520 &&
                   offsetof(psxRegisters, cycle) == 528 &&
                   offsetof(psxRegisters, subCycle) == 800 &&
                   offsetof(psxRegisters, subCycleStep) == 804 &&
                   offsetof(psxRegisters, stop) == 812 &&
                   offsetof(psxRegisters, dloadSel) == 815 &&
                   offsetof(psxRegisters, dloadReg) == 816 &&
                   offsetof(psxRegisters, dloadVal) == 820 &&
                   offsetof(psxRegisters, ptrs.memRLUT) == 856 &&
                   offsetof(psxRegisters, ptrs.memWLUT) == 860 &&
                   PSXM_SHIFT == 19,
               "Native pack ABI v1");

static unsigned nano_native_instructions;

static unsigned nano_try_block(const struct nano_block *table, psxRegisters *r,
                               unsigned remaining) {
  u32 pc = r->pc & 0x1fffffff;
  const struct nano_block *b =
      &table[((pc >> 2) ^ (pc >> 10)) & (NATIVE_SLOTS - 1)];
  if (b->address != pc || !b->instructions || b->instructions > remaining ||
      r->dloadReg[0] || r->dloadReg[1] || r->branching)
    return 0;
  const u32 *text = nano_instruction_words(r, r->pc, b->instructions);
  if (!text)
    return 0;
  for (unsigned i = 0; i < b->instructions; i++)
    if (text[i] != b->words[i])
      return 0;
  unsigned n = b->run(r, text, r->pc);
  nano_native_instructions += n;
  return n;
}

#ifdef NANO_PAL_PAGES
#include "pal/runtime.h"
unsigned nano_game_misses, nano_other_ram, nano_bios_misses, nano_miss_pc[16], nano_miss_word[16];
struct active_pal_page {
    struct active_pal_page *parent;
    unsigned page;
    nano_page_fn fn;
    const u32 *live;
};
static struct active_pal_page *active_page;
int nano_page_in_use(unsigned page) {
    for (struct active_pal_page *p=active_page; p; p=p->parent)
        if (p->page==page) return 1;
    return 0;
}
unsigned nano_native_delay_slots, nano_untranslated_delay_slots, nano_delay_pc, nano_delay_word;
static unsigned nano_call_page(struct active_pal_page *page, psxRegisters *r, unsigned budget) {
    const struct nano_page_api api={psxBSC, psxSPC, nano_wait.pc};
    active_page=page;
    unsigned n=page->fn(r,&api,page->live,budget);
    active_page=page->parent;
    return n;
}
static int nano_prepared_slot(psxRegisters *r, u32 pc, u32 word) {
    if (!active_page) return 0;
    unsigned key=(pc & 0x1fffffff)>>10;
    struct active_pal_page next={active_page,key,active_page->fn,active_page->live};
    if (key!=active_page->page) {
        next.fn=nano_page_at(key);
        next.live=next.fn ? nano_instruction_words(r,pc & ~1023u,256) : NULL;
    }
    if (next.fn && next.live && nano_call_page(&next,r,0x80000001u)) {
        ++nano_native_delay_slots; return 1;
    }
    ++nano_untranslated_delay_slots; nano_delay_pc=pc; nano_delay_word=word; return 0;
}
static unsigned nano_run_page(psxRegisters *r, unsigned remaining) {
    unsigned pc=r->pc & 0x1fffffff;
    if (pc >= 0x200000 || (pc & 3) || r->branching) { ++nano_bios_misses; return 0; }
    const u32 *live=nano_instruction_words(r,r->pc & ~1023u,256);
    if (!live) return 0;
    struct active_pal_page page={active_page,pc>>10,nano_page_at(pc>>10),live};
    unsigned n=page.fn ? nano_call_page(&page,r,remaining) : 0;
    if (!n) {
        /* The HLE BIOS puts its service traps in low kernel RAM. */
        unsigned bios = pc < 0x1000 || (pc < 0x10000 && Config.HLE && (live[(pc&1023)>>2] >> 26)==59);
        if (bios) ++nano_bios_misses;
        else if ((pc >= 0x10000 && pc < 0x79000) || (pc >= 0x100000 && pc < 0x10d800)) ++nano_game_misses;
        else ++nano_other_ram;
        if (!bios) {
            for (unsigned i=0;i<16;i++)
                if (!nano_miss_pc[i] || nano_miss_pc[i]==pc) {
                    nano_miss_pc[i]=pc; nano_miss_word[i]=live[(pc&1023)>>2];break;
                }
        }
    }
    nano_pages_hits+=n;
    return n;
}
#endif
