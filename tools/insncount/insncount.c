/* QEMU TCG plugin: executed-instruction count per translation block, dumped when PREFIX.dump is created (then reset) and at exit.
   Build: make -C tools/insncount. Use: qemu-system-arm ... -plugin tools/insncount/insncount.dylib,out=PREFIX
   writes PREFIX.<n>.txt, lines "<hex vaddr> <insns in block> <times run>". tools/insncount/report.py turns it into a per-function table. */
#include <qemu-plugin.h>
#include <glib.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;
typedef struct { uint64_t vaddr; uint32_t n; uint64_t count; } blk_t;
static GPtrArray *blks; static GMutex lock; static char prefix[512] = "insncount"; static int seq;
static void dump(void) {
    char name[600]; snprintf(name, sizeof name, "%s.%d.txt", prefix, seq++);
    FILE *f = fopen(name, "w"); if (!f) return;
    g_mutex_lock(&lock);
    for (guint i = 0; i < blks->len; ++i) { blk_t *b = g_ptr_array_index(blks, i); uint64_t c = __atomic_exchange_n(&b->count, 0, __ATOMIC_RELAXED); if (c) fprintf(f, "%llx %u %llu\n", (unsigned long long)b->vaddr, b->n, (unsigned long long)c); }
    g_mutex_unlock(&lock); fclose(f);
}
static gpointer watch(gpointer p) {   /* touch PREFIX.dump to get a dump (QEMU itself uses SIGUSR1) */
    char t[620]; snprintf(t, sizeof t, "%s.dump", prefix);
    for (;;) { g_usleep(50000); if (access(t, F_OK) == 0) { unlink(t); dump(); } }
    return p;
}
static void tb_exec(unsigned int vcpu, void *ud) { __atomic_fetch_add(&((blk_t *)ud)->count, 1, __ATOMIC_RELAXED); }
static void tb_trans(qemu_plugin_id_t id, struct qemu_plugin_tb *tb) {
    blk_t *b = g_new0(blk_t, 1); b->vaddr = qemu_plugin_tb_vaddr(tb); b->n = (uint32_t)qemu_plugin_tb_n_insns(tb);
    g_mutex_lock(&lock); g_ptr_array_add(blks, b); g_mutex_unlock(&lock);
    qemu_plugin_register_vcpu_tb_exec_cb(tb, tb_exec, QEMU_PLUGIN_CB_NO_REGS, b);
}
static void at_exit(qemu_plugin_id_t id, void *p) { dump(); }
QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info, int argc, char **argv) {
    for (int i = 0; i < argc; ++i) if (!strncmp(argv[i], "out=", 4)) snprintf(prefix, sizeof prefix, "%s", argv[i] + 4);
    blks = g_ptr_array_new(); g_thread_new("insncount", watch, NULL);
    qemu_plugin_register_vcpu_tb_trans_cb(id, tb_trans); qemu_plugin_register_atexit_cb(id, at_exit, NULL);
    return 0;
}
