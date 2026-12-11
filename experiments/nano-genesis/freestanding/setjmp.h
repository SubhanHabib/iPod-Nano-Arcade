// Gwenesis uses longjmp(env, 1) for 68000 address-error exceptions.
// GCC's freestanding builtins implement that subset without a host OS.
#pragma once
typedef void *jmp_buf[5];
#define setjmp(env) __builtin_setjmp(env)
#define longjmp(env, value) __builtin_longjmp(env, value)
