@ Original GBA test. Red on a fresh cartridge, green when battery RAM holds
@ the marker. A writes the marker. B clears it.
.arm
.text
.global _start
_start:
    b init
.org 0xa0
.ascii "SAVE PROBE  "
.ascii "TSTS01"
.byte 0x96
.org 0xc0
init:
    mov r0,#0x04000000
    mov r1,#0
    strh r1,[r0]
    ldr r2,=0x04000130
    mov r3,#0x0e000000
    mov r4,#0x05000000
loop:
    ldrh r5,[r2]
    tst r5,#1
    moveq r6,#0x5a
    streqb r6,[r3]
    tst r5,#2
    moveq r6,#0xff
    streqb r6,[r3]
    ldrb r6,[r3]
    cmp r6,#0x5a
    moveq r7,#0x3e0
    movne r7,#0x1f
    strh r7,[r4]
    b loop
    .ltorg
.ascii "SRAM_V113"
.balign 512,0xff
