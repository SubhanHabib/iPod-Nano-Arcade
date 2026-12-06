.syntax unified
.thumb

/* PCSX includes BIOS and CD routines with large local buffers. Run those
 * calls on app-owned memory and return on the resident's original stack. */
.section .bss.ps1_stack,"aw",%nobits
.balign 8
.global retail_stack
retail_stack:
    .space 48 * 1024
.global retail_stack_top
retail_stack_top:

.text
.macro core_call name, target
.global \name
.type \name, %function
.thumb_func
\name:
    push {r4, lr}
    mov r4, sp
    ldr r1, =retail_stack_top
    mov sp, r1
    bl \target
    mov sp, r4
    pop {r4, pc}
.size \name, . - \name
.endm
core_call retail_start_on_stack, retail_init_arena
core_call retail_step_on_stack, retail_next_frame
.section .note.GNU-stack,"",%progbits
