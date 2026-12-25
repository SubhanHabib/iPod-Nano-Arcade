/* Test cartridge for the Game Boy Advance (carts.py builds it with TYPE 1 SRAM, 2 flash 1M,
 * 3 EEPROM 8K): adds one to the count in the save. */
typedef volatile unsigned char vu8; typedef volatile unsigned short vu16; typedef volatile unsigned int vu32;
__asm__(".section .start,\"ax\"\n.arm\n.global _start\n_start: b go\n.space 188\ngo: ldr sp,=0x03007f00\nb cart_main\n.ltorg\n.text\n");
#define S ((vu8 *)0x0e000000)
#if TYPE == 1
__attribute__((used, aligned(4))) const char id[] = "SRAM_V113";
static int rd(int a) { return S[a]; }
static void wr(int n) { S[0] = (unsigned char)n; S[1] = 'S'; }
#elif TYPE == 2
__attribute__((used, aligned(4))) const char id[] = "FLASH1M_V103";
static int rd(int a) { return S[a]; }
static void cmd(int c) { S[0x5555] = 0xaa; S[0x2aaa] = 0x55; S[0x5555] = (unsigned char)c; }
static void wr(int n) {
    cmd(0x80); S[0x5555] = 0xaa; S[0x2aaa] = 0x55; S[0] = 0x30;
    cmd(0xa0); S[0] = (unsigned char)n;
    cmd(0xa0); S[1] = 'S';
}
#else
__attribute__((used, aligned(4))) const char id[] = "EEPROM_V124";
static vu16 bits[90];
static void dma(const volatile void *s, volatile void *d, int n) {
    *(vu32 *)0x040000d4 = (unsigned)s; *(vu32 *)0x040000d8 = (unsigned)d; *(vu32 *)0x040000dc = 0x80000000u | (unsigned)n;
    while (*(vu32 *)0x040000dc & 0x80000000u) { }
}
#define E ((vu16 *)0x0d000000)
static int rd(int a) {
    int r = 0;
    for (int i = 0; i < 17; ++i) bits[i] = i < 2;
    bits[16] = 0;
    dma(bits, E, 17); dma(E, bits, 68);
    for (int i = 0; i < 8; ++i) r = r << 1 | (bits[4 + a * 8 + i] & 1);
    return r;
}
static void wr(int n) {
    for (int i = 0; i < 81; ++i) bits[i] = 0;
    bits[0] = 1;
    for (int i = 0; i < 8; ++i) { bits[16 + i] = n >> (7 - i) & 1; bits[24 + i] = 'S' >> (7 - i) & 1; }
    dma(bits, E, 81);
}
#endif
void cart_main(void) {
    int n = rd(1) == 'S' ? rd(0) : 0;
    wr(n + 1);
    *(vu16 *)0x04000000 = 3; *(vu16 *)0x04000000 |= 0x400;
    for (int i = 0; i < 240 * 160; ++i) ((vu16 *)0x06000000)[i] = (unsigned short)(0x3e0 + n);
    for (;;) { }
}
