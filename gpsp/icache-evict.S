@ User-mode I-cache eviction for the gpSP dynarec. The firmware svc #70
@ selector 7 cleans the D-cache, but may not invalidate the I-cache, and user
@ mode cannot issue CP15 cache ops. Running a 128 KiB straight-line sled several
@ times pushes any stale instruction lines (and branch predictions) out (Cortex-A5 I-cache <= 64 KiB; replacement is pseudo-random, so each pass only evicts a line with some probability).
    .text
    .arm
    .align 6
    .global nano_icache_evict
nano_icache_evict:
    push {r4, lr}
    movs r4, r0
    beq 2f
1:  bl nano_icache_sled
    subs r4, r4, #1
    bne 1b
2:  pop {r4, pc}
nano_icache_sled:
    @ Every slot is a taken branch to the next word, so the sled also
    @ overwrites branch-predictor entries left by reused translation-cache
    @ addresses (user mode cannot issue BPIALL).
    .rept 32767
    b . + 4
    .endr
    bx lr
