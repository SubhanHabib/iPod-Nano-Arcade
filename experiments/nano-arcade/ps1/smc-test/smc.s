# Synthetic PS1 test for stale dynarec code (no game data); run with run.sh in this folder.
# Bars from the top: 0 white = finished (gray while running);
# 1 CPU store SMC, 2 $sp-based store SMC, 3 store in a taken branch's delay slot,
# 4 OT DMA6 over compiled code, 5 missed write caught at interrupt resume,
# 6 reserved instruction still delivered to the game. green = pass, red = fail.
# The results are also in PS1 RAM: 0x80030010 + bar * 4 = 0x101 pass / 0x100 fail,
# 0x80030040 = 0x600df00d when finished (run.sh reads them over QMP).
        .set noreorder
        .set noat
        .text
        .globl _start
_start:                                 # 0x80010000
        lui     $sp, 0x801f
        ori     $sp, $sp, 0xff00
        mtc0    $zero, $12              # interrupts off
        nop
        lui     $s6, 0x1f80             # I/O base
        sw      $zero, 0x1814($s6)      # GP1 reset
        lui     $t0, 0x0300
        sw      $t0, 0x1814($s6)        # display on
        lui     $t0, 0x0800
        ori     $t0, $t0, 1
        sw      $t0, 0x1814($s6)        # 320x240 NTSC 15bpp
        lui     $t0, 0x0500
        sw      $t0, 0x1814($s6)        # display start 0,0
        lui     $t0, 0x06c6
        ori     $t0, $t0, 0x0260
        sw      $t0, 0x1814($s6)        # h range
        lui     $t0, 0x0704
        ori     $t0, $t0, 0x0010
        sw      $t0, 0x1814($s6)        # v range
        lui     $t0, 0xe100
        ori     $t0, $t0, 0x0400
        sw      $t0, 0x1810($s6)
        lui     $t0, 0xe300
        sw      $t0, 0x1810($s6)
        lui     $t0, 0xe403
        ori     $t0, $t0, 0xbd3f
        sw      $t0, 0x1810($s6)
        lui     $t0, 0xe500
        sw      $t0, 0x1810($s6)
        # clear screen
        lui     $t0, 0x0200
        sw      $t0, 0x1810($s6)
        sw      $zero, 0x1810($s6)
        lui     $t0, 240
        ori     $t0, $t0, 320
        sw      $t0, 0x1810($s6)
        lui     $a1, 0x0280             # bar 0 gray: running
        ori     $a1, $a1, 0x8080
        bal     fill
        move    $a2, $zero

        # own exception vector: 0x80000080: j 0x80011000
        lui     $t0, 0x8000
        lui     $t1, 0x0800
        ori     $t1, $t1, 0x4400
        sw      $t1, 0x80($t0)
        sw      $zero, 0x84($t0)
        bal     flush
        nop
        lui     $s5, 0x8003             # vars: 0 IRQCNT, 4 RICAUSE, 8 RIEPC
        sw      $zero, 0($s5)
        sw      $zero, 4($s5)
        sw      $zero, 8($s5)
        sw      $zero, 0x40($s5)

        # ---- 1: plain CPU store over compiled code
        lui     $t9, 0x8002
        jalr    $t9
        nop
        lui     $t0, 0x8002
        lui     $t1, 0x2402
        ori     $t1, $t1, 2             # addiu v0,zero,2
        sw      $t1, 0($t0)
        lui     $t9, 0x8002
        jalr    $t9
        nop
        addiu   $a0, $v0, -2
        sltiu   $a0, $a0, 1
        bal     result
        li      $a2, 1

        # ---- 2: $sp-based store over compiled code
        lui     $t9, 0x8002
        ori     $t9, $t9, 0x1000
        jalr    $t9
        nop
        move    $s7, $sp
        lui     $sp, 0x8002
        ori     $sp, $sp, 0x1000
        lui     $t1, 0x2402
        ori     $t1, $t1, 2
        sw      $t1, 0($sp)
        move    $sp, $s7
        lui     $t9, 0x8002
        ori     $t9, $t9, 0x1000
        jalr    $t9
        nop
        addiu   $a0, $v0, -2
        sltiu   $a0, $a0, 1
        bal     result
        li      $a2, 2

        # ---- 3: store in the delay slot of a taken branch, then a same-base store
        lui     $t9, 0x8002
        ori     $t9, $t9, 0x2000
        jalr    $t9
        nop
        lui     $t2, 0x8002
        ori     $t2, $t2, 0x2000
        lui     $t1, 0x2402
        ori     $t1, $t1, 2
        bne     $t1, $zero, 1f
        sw      $t1, 0($t2)             # delay slot
        sw      $t3, 4($t2)             # not reached
1:      lui     $t9, 0x8002
        ori     $t9, $t9, 0x2000
        jalr    $t9
        nop
        addiu   $a0, $v0, -2
        sltiu   $a0, $a0, 1
        bal     result
        li      $a2, 3

        # ---- 4: OT clear DMA (ch 6) over compiled code at 0x80111028
        lui     $t0, 0x8011
        ori     $t0, $t0, 0x1024
        sw      $zero, 0($t0)           # nop
        lui     $t1, 0x2402
        ori     $t1, $t1, 1
        sw      $t1, 4($t0)             # addiu v0,zero,1
        lui     $t1, 0x03e0
        ori     $t1, $t1, 0x0008
        sw      $t1, 8($t0)             # jr ra
        sw      $zero, 12($t0)          # nop
        bal     flush                   # (fresh code: make sure nothing stale)
        nop
        lui     $t9, 0x8011
        ori     $t9, $t9, 0x1028
        jalr    $t9
        nop
        lw      $t0, 0x10f0($s6)        # DPCR: enable ch 6
        lui     $t1, 0x0800
        or      $t0, $t0, $t1
        sw      $t0, 0x10f0($s6)
        lui     $t0, 0x0011
        ori     $t0, $t0, 0x1028
        sw      $t0, 0x10e0($s6)        # MADR
        li      $t0, 2
        sw      $t0, 0x10e4($s6)        # BCR: 2 words
        lui     $t0, 0x1100
        ori     $t0, $t0, 2
        sw      $t0, 0x10e8($s6)        # CHCR: start
        nop
        nop
        # now [0x80111028] = 0x00111024 = and v0,zero,s1 -> v0 = 0
        lui     $t9, 0x8011
        ori     $t9, $t9, 0x1028
        jalr    $t9
        nop
        sltiu   $a0, $v0, 1
        bal     result
        li      $a2, 4

        # ---- 5: write missed (no SMC check), caught when an interrupt returns into the block
        li      $t0, 3
        sw      $t0, 0($s5)             # IRQCNT = 3: one pass
        lui     $t9, 0x8002
        ori     $t9, $t9, 0x3000
        jalr    $t9
        nop
        move    $s0, $zero
        move    $s1, $zero
        lui     $t0, 0x8002
        ori     $t0, $t0, 0x3000
        lui     $t1, 0x2631
        ori     $t1, $t1, 1             # addiu s1,s1,1
        sw      $t1, 0($t0)
        sw      $zero, 0($s5)           # IRQCNT = 0
        sw      $zero, 0x1070($s6)      # ack all
        li      $t0, 1
        sw      $t0, 0x1074($s6)        # I_MASK = vblank
        li      $t0, 0x401
        mtc0    $t0, $12                # IEc + IM2
        nop
        lui     $t9, 0x8002
        ori     $t9, $t9, 0x3000
        jalr    $t9
        nop
        mtc0    $zero, $12
        nop
        sw      $s0, 0x44($s5)
        sw      $s1, 0x48($s5)
        sltu    $a0, $zero, $s1
        bal     result
        li      $a2, 5

        # ---- 6: reserved instruction at 0x80111024 (0x00ffffff from the OT DMA)
        sw      $zero, 4($s5)
        sw      $zero, 8($s5)
        lui     $t9, 0x8011
        ori     $t9, $t9, 0x1024
        lui     $t0, 0x00ff
        ori     $t0, $t0, 0xffff
        sw      $t0, 0($t9)             # (already there after test 4; make sure)
        bal     flush
        nop
        lui     $t9, 0x8011
        ori     $t9, $t9, 0x1024
        jalr    $t9
        nop
        lw      $t0, 4($s5)
        lw      $t1, 8($s5)
        srl     $t0, $t0, 2
        andi    $t0, $t0, 0x1f
        addiu   $t0, $t0, -10
        sltiu   $a0, $t0, 1
        lui     $t2, 0x8011
        ori     $t2, $t2, 0x1024
        bne     $t1, $t2, 2f
        nop
        b       3f
        nop
2:      move    $a0, $zero
3:      bal     result
        li      $a2, 6

        lui     $t0, 0x600d
        ori     $t0, $t0, 0xf00d
        sw      $t0, 0x40($s5)          # finished
        lui     $a1, 0x02ff             # bar 0 white: finished
        ori     $a1, $a1, 0xffff
        bal     fill
        move    $a2, $zero
4:      b       4b
        nop

# a0 = pass, a2 = bar
result: move    $s4, $ra
        sll     $t8, $a2, 2
        addu    $t8, $t8, $s5
        addiu   $t9, $a0, 0x100         # 0x101 pass, 0x100 fail
        sw      $t9, 0x10($t8)          # 0x80030010 + bar*4
        lui     $a1, 0x0200
        beq     $a0, $zero, 5f
        ori     $a1, $a1, 0x00ff        # red
        lui     $a1, 0x0200
        ori     $a1, $a1, 0xff00        # green
5:      bal     fill
        nop
        jr      $s4
        nop
# a1 = GP0 fill command + colour, a2 = bar
fill:   sw      $a1, 0x1810($s6)
        sll     $t8, $a2, 5
        addiu   $t8, $t8, 16
        sll     $t8, $t8, 16
        ori     $t8, $t8, 16
        sw      $t8, 0x1810($s6)
        lui     $t8, 24
        ori     $t8, $t8, 288
        sw      $t8, 0x1810($s6)
        jr      $ra
        nop
flush:  addiu   $t2, $zero, 0xa0
        jr      $t2
        addiu   $t1, $zero, 0x44

        .org    0x1000                  # 0x80011000: exception handler
        mfc0    $k0, $13
        nop
        andi    $k0, $k0, 0x7c
        bne     $k0, $zero, 6f
        nop
        lui     $k0, 0x1f80
        sw      $zero, 0x1070($k0)
        lui     $k0, 0x8003
        lw      $k1, 0($k0)
        nop
        addiu   $k1, $k1, 1
        sw      $k1, 0($k0)
        mfc0    $k0, $14
        nop
        jr      $k0
        .word   0x42000010              # rfe
6:      lui     $k0, 0x8003
        mfc0    $k1, $13
        nop
        sw      $k1, 4($k0)
        mfc0    $k1, $14
        nop
        sw      $k1, 8($k0)
        addiu   $k1, $k1, 4
        jr      $k1
        .word   0x42000010              # rfe

        .org    0x10000                 # 0x80020000
        addiu   $v0, $zero, 1
        jr      $ra
        nop
        .org    0x11000                 # 0x80021000
        addiu   $v0, $zero, 1
        jr      $ra
        nop
        .org    0x12000                 # 0x80022000
        addiu   $v0, $zero, 1
        jr      $ra
        nop
        nop
        .org    0x13000                 # 0x80023000: loop until 3 interrupts
7:      addiu   $s0, $s0, 1
        lui     $t0, 0x8003
        lw      $t0, 0($t0)
        nop
        sltiu   $t1, $t0, 3
        bne     $t1, $zero, 7b
        nop
        jr      $ra
        nop
        .org    0x14000
