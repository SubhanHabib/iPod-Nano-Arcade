// The NanoApp has no CRT. Run the core's C++ constructors on each launch.
// Its global objects and mixer buffers have the same lifetime as the app arena.
extern void (*__init_array_start[])(void), (*__init_array_end[])(void);
void nano_constructors(void) {
    for (void (**p)(void) = __init_array_start; p < __init_array_end; p++)
        (*p)();
}
void *__dso_handle;
int __aeabi_atexit(void *arg, void (*fn)(void *), void *dso) {
    (void)arg;
    (void)fn;
    (void)dso;
    return 0;
}
