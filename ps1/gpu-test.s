# Original PS-X EXE. Draws a moving flat-shaded triangle and a floor using GP0.
# PS1 I_STAT bit 0 supplies VBlank for pacing. All instructions are MIPS-I.
.set noreorder
.text
.globl _start
_start:
    lui   $s0,0x1f80
    ori   $s0,$s0,0x1810
    lui   $s1,0x1f80
    ori   $s1,$s1,0x1070
    lui   $t0,0x0300
    sw    $t0,4($s0)
    lui   $t0,0x0800
    ori   $t0,$t0,1
    sw    $t0,4($s0)
    lui   $t0,0xe300
    sw    $t0,0($s0)
    lui   $t0,0xe403
    ori   $t0,$t0,0xbd3f
    sw    $t0,0($s0)
    ori   $s2,$zero,0
wait:
    lw    $t0,0($s1)
    nop
    andi  $t0,$t0,1
    beq   $t0,$zero,wait
    nop
    sw    $zero,0($s1)
    lui   $t0,0x0248
    ori   $t0,$t0,0x2818
    sw    $t0,0($s0)
    sw    $zero,0($s0)
    lui   $t0,240
    ori   $t0,$t0,320
    sw    $t0,0($s0)
    lui   $t0,0x0278
    ori   $t0,$t0,0x6038
    sw    $t0,0($s0)
    lui   $t0,170
    sw    $t0,0($s0)
    lui   $t0,70
    ori   $t0,$t0,320
    sw    $t0,0($s0)
    lui   $t0,0x2040
    ori   $t0,$t0,0xb8f8
    sw    $t0,0($s0)
    lui   $t0,53
    addiu $t0,$t0,60
    addu  $t0,$t0,$s2
    sw    $t0,0($s0)
    lui   $t0,166
    addiu $t0,$t0,12
    addu  $t0,$t0,$s2
    sw    $t0,0($s0)
    addiu $t0,$t0,100
    sw    $t0,0($s0)
    addiu $s2,$s2,2
    andi  $s2,$s2,127
    beq   $zero,$zero,wait
    nop
