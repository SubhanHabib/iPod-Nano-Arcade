.section .rodata
.balign 4
.global demo,demo_end
demo: .incbin "build/GpuTest.exe"
demo_end:
