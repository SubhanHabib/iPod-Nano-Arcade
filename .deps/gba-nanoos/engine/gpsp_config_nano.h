/* NanoOS override of gpSP's gpsp_config.h (force-included): bigger JIT caches.
 * 256K/64K made Sonic flush and retranslate while scrolling; the app image has ~7 MB free below HEAP2. */
#ifndef GPSP_CONFIG_H
#define GPSP_CONFIG_H
#define GPSP_NAME                "gpSP"
#define GPSP_VERSION             "v1.1.0"
#define GPSP_NETPACKET_VERSION   "gpSP v1.0"
#ifndef ROM_BUFFER_SIZE
#define ROM_BUFFER_SIZE 32
#endif
#define ROM_TRANSLATION_CACHE_SIZE (4 * 1024 * 1024)
#define RAM_TRANSLATION_CACHE_SIZE (512 * 1024)
#define TRANSLATION_CACHE_LIMIT_THRESHOLD (1024 * 2)
#define ROM_BRANCH_HASH_BITS                           16
#define ROM_BRANCH_HASH_SIZE   (1 << ROM_BRANCH_HASH_BITS)
#define MAX_RFU_NETPLAYERS       32
#define MAX_SERMULT_NETPLAYERS    4
#endif
