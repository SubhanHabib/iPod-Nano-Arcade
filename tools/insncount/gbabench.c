/* Synthetic GBA cartridge for tools/insncount/gbabench.py (no game data).
 * MODE 1: a typical tile game: four text backgrounds, 128 sprites (some blended), scroll changes, an OAM
 *         copy by DMA and some game logic every frame, DirectSound A on timer 0 with DMA1.
 * MODE 2: CPU bound: mode 4 bitmap, a big integer/memory loop every frame, little else. */
typedef volatile unsigned char vu8; typedef volatile unsigned short vu16; typedef volatile unsigned int vu32;
__asm__(".section .start,\"ax\"\n.arm\n.global _start\n_start: b go\n.space 188\ngo: ldr sp,=0x03007f00\nb cart_main\n.ltorg\n.text\n");
__attribute__((used, aligned(4))) const char id[] = "SRAM_V113";
#define R16(a) (*(vu16 *)(a))
#define R32(a) (*(vu32 *)(a))
static unsigned seed = 12345;
static unsigned rnd(void) { seed = seed * 1664525u + 1013904223u; return seed >> 8; }
static unsigned short oam[128 * 4];
static unsigned game[2048];
static unsigned char snd[4096];
static void fill16(unsigned a, unsigned n, unsigned mask) { for (unsigned i = 0; i < n; ++i) R16(a + 2 * i) = (unsigned short)(rnd() & mask); }
static void logic(int f) {
    unsigned a = f, b = 7;
    for (int i = 0; i < 2048; ++i) {                       /* mixed integer work, table walk, branches */
        a = a * 33 + game[(i * 7 + a) & 2047];
        if (a & 4) b += a >> 3; else b ^= a << 2;
        game[i] = a ^ b;
    }
}
void cart_main(void) {
    fill16(0x05000000, 512, 0x7fff);                       /* palettes */
    fill16(0x06000000, 0x8000, 0xffff);                    /* BG and OBJ tiles (first 64 KiB) */
    fill16(0x06010000, 0x4000, 0xffff);
    for (int i = 0; i < 4096; ++i) snd[i] = (unsigned char)rnd();
    if (MODE == 1) {
        for (int bg = 0; bg < 4; ++bg) {                   /* maps at screen blocks 24.. */
            unsigned map = 0x06000000 + (24 + bg * 2) * 0x800;
            for (int i = 0; i < 32 * 32 * (bg == 2 ? 2 : 1); ++i) R16(map + 2 * i) = (unsigned short)((rnd() & 0x1ff) | (rnd() & 0xf) << 12 | (rnd() & 3) << 10);
            R16(0x04000008 + 2 * bg) = (unsigned short)(bg | bg << 2 | (24 + bg * 2) << 8 | (bg == 2) << 14);
        }
        for (int i = 0; i < 128; ++i) {
            unsigned shape = rnd() % 3, size = rnd() & 3;
            oam[i * 4] = (unsigned short)((rnd() % 160) | (i % 5 == 0 ? 1 << 10 : 0) | shape << 14);
            oam[i * 4 + 1] = (unsigned short)((rnd() % 240) | size << 14);
            oam[i * 4 + 2] = (unsigned short)((rnd() & 0xff) | (rnd() & 15) << 12 | 1 << 10);
        }
        R16(0x04000050) = 0x0050 | 0x0f00 >> 0;            /* alpha blend: 1st target OBJ, 2nd BG */
        R16(0x04000052) = 0x0808;
        R16(0x04000050) = 1 << 4 | 1 << 6 | 0x3f00 & 0x0f00;
        R16(0x04000082) = 0x0b04; R16(0x04000084) = 0x80;  /* DirectSound A, timer 0 at 16 kHz */
        R16(0x04000100) = 0xfc00; R16(0x04000102) = 0x80;
        R32(0x040000bc) = (unsigned)snd; R32(0x040000c0) = 0x040000a0; R32(0x040000c4) = 0xb6400000u;
        R16(0x04000000) = 0x1f40;
    } else {
        R16(0x04000000) = 4 | 0x400;
        for (unsigned i = 0; i < 240 * 160 / 2; ++i) R16(0x06000000 + 2 * i) = (unsigned short)(rnd());
    }
    for (int i = 0; i < 2048; ++i) game[i] = rnd();
    for (int f = 0;; ++f) {
        while (R16(0x04000006) >= 160) { }
        while (R16(0x04000006) < 160) { }
        if (MODE == 1) {
            for (int bg = 0; bg < 4; ++bg) { R16(0x04000010 + 4 * bg) = (unsigned short)(f * (bg + 1)); R16(0x04000012 + 4 * bg) = (unsigned short)(f * bg / 2); }
            for (int i = 0; i < 128; ++i) { oam[i * 4 + 1] = (oam[i * 4 + 1] & 0xfe00) | (((oam[i * 4 + 1] & 0x1ff) + 1 + (i & 3)) & 0x1ff) % 240; }
            R32(0x040000d4) = (unsigned)oam; R32(0x040000d8) = 0x07000000; R32(0x040000dc) = 0x80000000u | 256;
            logic(f);
        } else {
            for (int k = 0; k < 6; ++k) logic(f + k);
            R16(0x04000000) ^= 0x10;
        }
    }
}
