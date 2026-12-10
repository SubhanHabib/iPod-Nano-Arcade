/* PS1 SDK-style timed polling loop. Recognize the operations in live guest
 * RAM; run whole iterations only while no emulated event can be observed.
 * An ordinary interpreter step handles both exits and the interrupt boundary. */
/* The countdown block decrements a RAM word and checks its limit. The poll
 * block reads a second word and branches back while it is below the target.
 * Both branch delay slots are NOPs. The scratch register ends each full
 * iteration with the signed comparison result, one. */
struct nano_poll_loop {
    u32 pc, poll_pc, flag_addr;
    unsigned scratch, base, limit, target;
    s16 offset;
    u32 body[8], poll[6];
};
static struct nano_poll_loop nano_wait;
static const u32 *nano_instruction_words(psxRegisters *r, u32 pc, unsigned words) {
    u8 *ptr;
    const unsigned mask = (1u << PSXM_SHIFT) - 1;
    if ((pc & 3) || (pc & mask) > mask + 1 - words * 4 || !psxm_(&ptr, r, pc, 0))
        return NULL;
    return (const u32 *)ptr;
}
static int nano_identify_loop(psxRegisters *r) {
    u32 pc = r->pc;
    const u32 *b = nano_instruction_words(r, pc, 8);
    if (!b || b[0] >> 26 != 35 || b[1] || b[5] || b[7])
        return 0;
    unsigned v = _fRt_(b[0]), base = _fRs_(b[0]), limit = _fRt_(b[6]);
    if (!v || v == base || v == limit || b[2] != ((9u << 26) | (v << 21) | (v << 16) | 0xffff) ||
        b[3] != (b[0] ^ ((35u ^ 43u) << 26)) || b[4] != b[0] || b[6] >> 26 != 5 || _fRs_(b[6]) != v)
        return 0;
    u32 poll_pc = pc + 28 + (s16)b[6] * 4;
    const u32 *p = nano_instruction_words(r, poll_pc, 6);
    if (!p || p[0] >> 16 != ((15u << 10) | v) || p[2] || p[5] || p[1] >> 16 != ((35u << 10) | (v << 5) | v))
        return 0;
    unsigned target = _fRt_(p[3]);
    if (v == target || p[3] != ((v << 21) | (target << 16) | (v << 11) | 42) ||
        p[4] >> 16 != ((5u << 10) | (v << 5)) || poll_pc + 20 + (s16)p[4] * 4 != pc)
        return 0;
    nano_wait.pc = pc;
    nano_wait.poll_pc = poll_pc;
    nano_wait.scratch = v;
    nano_wait.base = base;
    nano_wait.limit = limit;
    nano_wait.target = target;
    nano_wait.offset = (s16)b[0];
    nano_wait.flag_addr = ((p[0] & 0xffff) << 16) + (s16)p[1];
    memcpy(nano_wait.body, b, sizeof(nano_wait.body));
    memcpy(nano_wait.poll, p, sizeof(nano_wait.poll));
    return 1;
}
static unsigned nano_poll_iterations(psxRegisters *r, unsigned remaining) {
    const struct nano_poll_loop *w = &nano_wait;
    unsigned n = remaining / 12; /* 12 instructions dispatched, two delay slots */
    if (!n || r->dloadReg[0] || r->dloadReg[1] || r->branching || r->biosBranchCheck == w->pc ||
        r->biosBranchCheck == w->poll_pc)
        return 0;
    const u32 *b = nano_instruction_words(r, w->pc, 8);
    const u32 *p = nano_instruction_words(r, w->poll_pc, 6);
    if (!b || !p || memcmp(b, w->body, sizeof(w->body)) || memcmp(p, w->poll, sizeof(w->poll))) {
        nano_wait.pc = ~0u;
        return 0;
    }
    u32 addr = (r->GPR.r[w->base] + w->offset) & ~3u;
    u8 *count, *read_count, *flag;
    if (!psxm_(&count, r, addr, 1) || !psxm_(&read_count, r, addr, 0) || read_count != count ||
        !psxm_(&flag, r, w->flag_addr & ~3u, 0) || count == flag)
        return 0;
    uintptr_t a = (uintptr_t)count;
    if (a - (uintptr_t)b < sizeof(w->body) || a - (uintptr_t)p < sizeof(w->poll))
        return 0;
    if ((s32) * (const u32 *)flag >= (s32)r->GPR.r[w->target])
        return 0;
    u32 old = *(const u32 *)count;
    /* Stop before the iteration that takes a different branch. A zero
       distance puts that exit a full 32-bit counter wrap away. */
    u32 until_exit = old - r->GPR.r[w->limit];
    if (until_exit && n >= until_exit)
        n = until_exit - 1;
    if ((r->CP0.n.SR & 0x401) == 0x401 && (psxHu32_(r, 0x1070) & psxHu32_(r, 0x1074)))
        return 0;
    s32 deadline = (r->psxNextsCounter + r->psxNextCounter) - r->cycle;
    for (u32 bits = r->interrupt; bits; bits &= bits - 1) {
        s32 delta = r->event_cycles[__builtin_ctz(bits)] - r->cycle;
        if (delta < deadline)
            deadline = delta;
    }
    if (deadline <= 0)
        return 0;
    uint64_t ticks;
    for (; n; n >>= 1) {
        ticks = r->subCycle + (uint64_t)n * 14u * r->subCycleStep;
        if ((ticks >> 16) < (u32)deadline)
            break;
    }
    if (!n)
        return 0;
    *(u32 *)count = old - n;
    r->GPR.r[w->scratch] = 1;
    r->cycle += ticks >> 16;
    r->subCycle = ticks & 0xffff;
    r->branchSeen = R3000A_BRANCH_TAKEN;
    r->code = 0;
    psxBranchTest(r);
    return n * 12;
}
