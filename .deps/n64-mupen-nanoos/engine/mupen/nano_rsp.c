/* NanoOS: replaces cxd4's module.c (plugin entry, config file, signals). cxd4 is CC0.
 * Graphics tasks run on the RSP interpreter (LLE); audio tasks are skipped (no sound). */
#include <string.h>
#include "module.h"
#include "su.h"

RSP_INFO RSP_INFO_NAME;
p_func GBI_phase;
extern void nano_log(const char *fmt, ...);

static unsigned rsp_seed = 12345;
static u32 rsp_rand(void) { rsp_seed = rsp_seed * 1103515245u + 12345u; return rsp_seed >> 1; }

NOINLINE void message(const char *body) { nano_log("RSP: %s", body); }
NOINLINE void update_conf(const char *source) { (void)source; }
NOINLINE void export_data_cache(void) {}
NOINLINE void export_instruction_cache(void) {}
void export_SP_memory(void) {}
static void no_LLE(void) {}

static void init_regs(void)
{
    size_t i, j;
    for (i = 0; i < N; i++) {
        VACC_H[i] = 0; VACC_M[i] = 0; VACC_L[i] = 0;
        cf_ne[i] = cf_co[i] = cf_clip[i] = cf_comp[i] = cf_vce[i] = FALSE;
    }
    for (i = 0; i < 32; i++) SR[i] = rsp_rand();
    SR[0] = 0;
    for (i = 0; i < 32; i++)
        for (j = 0; j < N; j++) VR[i][j] = (u16)rsp_rand();
    *(RSP_INFO_NAME.SP_PC_REG) = 0x04001000;
    *CR[0x0] = 0; *CR[0x1] = 0; *CR[0x2] = 0; *CR[0x3] = 0;
    *CR[0x4] = 1; *CR[0x5] = 0; *CR[0x6] = 0; *CR[0x7] = 0;
    *CR[0x8] = 0; *CR[0x9] = 0; *CR[0xA] = 0;
    *CR[0xB] &= 0x100;
    *CR[0xC] = 0x0000FFFF;
    *CR[0xF] = 0;
    *CR[0xB] |= 0x000000A8;
}

void nano_rsp_init(RSP_INFO info, unsigned long max_address)
{
    memset(conf, 0, 32);
    CFG_HLE_GFX = 0;   /* display lists on the RSP interpreter */
    CFG_HLE_AUD = 1;   /* audio lists go to ProcessAlistList (does nothing here) */
    RSP_INFO_NAME = info;
    DRAM = GET_RSP_INFO(RDRAM);
    DMEM = GET_RSP_INFO(DMEM);
    IMEM = GET_RSP_INFO(IMEM);
    CR[0x0] = &GET_RCP_REG(SP_MEM_ADDR_REG);
    CR[0x1] = &GET_RCP_REG(SP_DRAM_ADDR_REG);
    CR[0x2] = &GET_RCP_REG(SP_RD_LEN_REG);
    CR[0x3] = &GET_RCP_REG(SP_WR_LEN_REG);
    CR[0x4] = &GET_RCP_REG(SP_STATUS_REG);
    CR[0x5] = &GET_RCP_REG(SP_DMA_FULL_REG);
    CR[0x6] = &GET_RCP_REG(SP_DMA_BUSY_REG);
    CR[0x7] = &GET_RCP_REG(SP_SEMAPHORE_REG);
    CR[0x8] = &GET_RCP_REG(DPC_START_REG);
    CR[0x9] = &GET_RCP_REG(DPC_END_REG);
    CR[0xA] = &GET_RCP_REG(DPC_CURRENT_REG);
    CR[0xB] = &GET_RCP_REG(DPC_STATUS_REG);
    CR[0xC] = &GET_RCP_REG(DPC_CLOCK_REG);
    CR[0xD] = &GET_RCP_REG(DPC_BUFBUSY_REG);
    CR[0xE] = &GET_RCP_REG(DPC_PIPEBUSY_REG);
    CR[0xF] = &GET_RCP_REG(DPC_TMEM_REG);
    init_regs();
    MF_SP_STATUS_TIMEOUT = 32767;
    GET_RCP_REG(SP_PC_REG) &= 0x00000FFFu;
    GBI_phase = GET_RSP_INFO(ProcessRdpList);
    if (GBI_phase == NULL) GBI_phase = no_LLE;
    su_max_address = max_address;
}

extern int n64_gpu;
void nano_gl_dlist(void);
unsigned int nano_rsp_cycles(unsigned int cycles)
{
    u32 task_type;
    unsigned i;
    if (GET_RCP_REG(SP_STATUS_REG) & 0x00000003) return 0;
    memcpy(&task_type, DMEM + 0xFC0, 4);
    switch (task_type) {
    case 1: /* graphics: HLE on the MBX when the GL path is on, else the LLE RSP */
        if (!n64_gpu) break;
        nano_gl_dlist();
        GET_RCP_REG(SP_STATUS_REG) |= SP_STATUS_SIG2 | SP_STATUS_BROKE | SP_STATUS_HALT;
        if (GET_RCP_REG(SP_STATUS_REG) & SP_STATUS_INTR_BREAK) {
            GET_RCP_REG(MI_INTR_REG) |= 0x00000001;
            GET_RSP_INFO(CheckInterrupts)();
        }
        return 0;
    case 2: /* audio: skipped, the task ends at once */
        GET_RCP_REG(SP_STATUS_REG) |= SP_STATUS_SIG2 | SP_STATUS_BROKE | SP_STATUS_HALT;
        if (GET_RCP_REG(SP_STATUS_REG) & SP_STATUS_INTR_BREAK) {
            GET_RCP_REG(MI_INTR_REG) |= 0x00000001;
            GET_RSP_INFO(CheckInterrupts)();
        }
        return 0;
    default:
        break;
    }
#ifdef WAIT_FOR_CPU_HOST
    for (i = 0; i < NUMBER_OF_SCALAR_REGISTERS; i++) MFC0_count[i] = 0;
#endif
    (void)i;
    run_task();
    if (*CR[0x4] & SP_STATUS_BROKE) return cycles;
    else if (GET_RCP_REG(MI_INTR_REG) & 1) GET_RSP_INFO(CheckInterrupts)();
    else if (*CR[0x7] != 0) {}
#ifdef WAIT_FOR_CPU_HOST
    else MF_SP_STATUS_TIMEOUT = 16;
#endif
    *CR[0x4] &= ~SP_STATUS_HALT;
    return cycles;
}
