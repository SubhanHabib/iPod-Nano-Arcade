// 44VBA supplies the pipeline and the event deadline. Only immutable cartridge
// code with uniform sequential timing and no outstanding prefetch is batched.
extern "C" {
void hb_icache_invalidate(uint32_t, uint32_t);
bool hb_fs_exists(const char *);
uint32_t nano_thumb_run(uint32_t *regs, uint32_t flags, uintptr_t entry);
unsigned nano_jit_on, nano_jit_instructions, nano_jit_blocks, nano_jit_compiles;
}
static constexpr unsigned max_body = 12;
struct ThumbBlock {
   uint32_t pc;
   uint16_t length;
   uint16_t code[max_body + 1];
};
static ThumbBlock thumb_blocks[256];

extern "C" void nano_jit_start() {
   memset(thumb_blocks, 0, sizeof(thumb_blocks));
   nano_jit_blocks = nano_jit_compiles = nano_jit_instructions = 0;
   nano_jit_on = hb_fs_exists("/Data/Advance/jit-on.txt");
}

static bool jit_alu(unsigned op) {
   // Thumb-1 immediate shifts, three-operand add/sub, and immediate ALU.
   if (op < 0x4000) return true;
   // Low-register AND/EOR, TST/NEG/CMP/CMN/ORR, BIC/MVN. Other
   // instructions can access control state, memory, or take extra cycles.
   return op < 0x4080 || (op >= 0x4200 && op < 0x4340) ||
          (op >= 0x4380 && op < 0x4400);
}

static bool try_thumb_block() {
   const unsigned pc = bus.armNextPC;
   const unsigned region = pc >> 24;
   if (region < 8 || region > 12 || map[region].address != rom || bus.busPrefetchCount ||
       !jit_alu(cpuPrefetch[0]) || !jit_alu(cpuPrefetch[1])) return false;
   const unsigned offset = pc & 0x1ffffff;
   if (offset + 2 * (max_body + 2) > advance_rom_length ||
       (pc >> 24) != ((pc + 2 * (max_body + 2)) >> 24)) return false;
   ThumbBlock &b = thumb_blocks[((pc >> 1) ^ (pc >> 9)) & 255];
   if (b.pc && b.pc != pc) return false;
   if (!b.pc) {
      unsigned n = 0;
      while (n < max_body) {
         uint16_t op = CPUReadHalfWordQuick(pc + n * 2);
         if (!jit_alu(op)) break;
         b.code[n++] = op;
      }
      if (n < 2) return false;
      b.length = n;
      b.code[n] = 0x4770; // bx lr, the only control transfer in the block
      hb_icache_invalidate((uintptr_t)b.code, (n + 1) * 2);
      b.pc = pc;
      ++nano_jit_compiles;
   }
   const unsigned n = b.length;
   if (cpuPrefetch[0] != b.code[0] || cpuPrefetch[1] != b.code[1] ||
       (n > 2 && memcmp(rom + offset + 4, b.code + 2, (n - 2) * 2))) return false;
   const int ticks = 1 + memoryWaitSeq[region];
   // The interpreter checks the deadline after every guest instruction.
   if (cpuNextEvent - cpuTotalTicks <= (int)(n - 1) * ticks) return false;
   uint32_t flags = ((uint32_t)N_FLAG << 31) | ((uint32_t)Z_FLAG << 30) |
                    ((uint32_t)C_FLAG << 29) | ((uint32_t)V_FLAG << 28);
   flags = nano_thumb_run(&bus.reg[0].I, flags, (uintptr_t)b.code | 1);
   N_FLAG = flags >> 31;
   Z_FLAG = (flags >> 30) & 1;
   C_FLAG = (flags >> 29) & 1;
   V_FLAG = (flags >> 28) & 1;
   bus.armNextPC += 2 * n;
   bus.reg[15].I += 2 * n;
   THUMB_PREFETCH;
   bus.busPrefetch = false;
   clockTicks = ticks;
   cpuTotalTicks += n * ticks;
   nano_jit_instructions += n;
   ++nano_jit_blocks;
   return true;
}
