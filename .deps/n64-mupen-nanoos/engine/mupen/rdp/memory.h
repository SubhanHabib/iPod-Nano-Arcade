/* NanoOS: rokuyon's RDP reads and writes Mupen64Plus memory. Mupen keeps RDRAM and SP
 * memory as host-order 32-bit words, so bytes are at address^3 and halfwords at ^2. */
#pragma once
#include <cstdint>
extern "C" {
extern uint8_t *nano_rdp_dram, *nano_rdp_spmem;
extern uint32_t nano_rdp_dram_size;
}
namespace Memory {
inline uint8_t *where(uint32_t a, uint32_t bytes) {
    uint32_t p = a & 0x1FFFFFFF;
    if (p + bytes <= nano_rdp_dram_size) return nano_rdp_dram + p;
    if ((p & ~0x1FFFu) == 0x04000000 && (p & 0x1FFF) + bytes <= 0x2000) return nano_rdp_spmem + (p & 0x1FFF);
    return nullptr;
}
template <typename T> T read(uint32_t a);
template <typename T> void write(uint32_t a, T v);
template <> inline uint8_t read<uint8_t>(uint32_t a) {
    uint8_t *q = where(a, 1); return q ? *(uint8_t *)((uintptr_t)q ^ 3) : 0;
}
template <> inline uint16_t read<uint16_t>(uint32_t a) {
    uint8_t *q = where(a & ~1u, 2); return q ? *(uint16_t *)((uintptr_t)q ^ 2) : 0;
}
template <> inline uint32_t read<uint32_t>(uint32_t a) {
    uint8_t *q = where(a & ~3u, 4); return q ? *(uint32_t *)q : 0;
}
template <> inline uint64_t read<uint64_t>(uint32_t a) {
    uint8_t *q = where(a & ~3u, 8);
    if (!q) return 0;
    return (uint64_t)((uint32_t *)q)[0] << 32 | ((uint32_t *)q)[1];
}
template <> inline void write<uint8_t>(uint32_t a, uint8_t v) {
    uint8_t *q = where(a, 1); if (q) *(uint8_t *)((uintptr_t)q ^ 3) = v;
}
template <> inline void write<uint16_t>(uint32_t a, uint16_t v) {
    uint8_t *q = where(a & ~1u, 2); if (q) *(uint16_t *)((uintptr_t)q ^ 2) = v;
}
template <> inline void write<uint32_t>(uint32_t a, uint32_t v) {
    uint8_t *q = where(a & ~3u, 4); if (q) *(uint32_t *)q = v;
}
}
