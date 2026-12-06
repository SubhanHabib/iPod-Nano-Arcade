/* Slot 2 is disabled. Its existing 128 KiB buffer doubles as scratch for
 * writing or validating slot 1. A save record has an eight-byte header. */
.section .bss.nano_card,"aw",%nobits
.balign 4
.global nano_card_record
nano_card_record:
    .space 8
.global Mcd2Data
Mcd2Data:
    .space 128 * 1024
.section .note.GNU-stack,"",%progbits
