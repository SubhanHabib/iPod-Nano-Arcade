.syntax unified
.thumb
.text
.balign 4
.global nano_thumb_run
.type nano_thumb_run,%function
.thumb_func
nano_thumb_run:
    push.w {r4-r10,lr}
    mov r8, r0
    mov r9, r2
    msr APSR_nzcvq, r1
    ldmia.w r8, {r0-r7}
    blx r9
    stmia.w r8, {r0-r7}
    mrs r0, APSR
    pop.w {r4-r10,pc}
.size nano_thumb_run,.-nano_thumb_run
