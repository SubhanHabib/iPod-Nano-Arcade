#pragma once
#include <stdbool.h>
#include <stdint.h>

/* These world coordinates are shared by the PAL disc and C1. Arm only after
   seeing the spawn side of the line, so a level change cannot start a sample. */
struct beach_meter {
    int previous_z, start_z, end_z;
    unsigned start_us, elapsed_us, updates, pictures;
    bool active, done;
};
static inline void beach_sample(struct beach_meter *m, int z, bool changed, unsigned now) {
    if (!m->done && m->active) {
        ++m->updates;
        m->pictures += changed;
        if (z <= 30000000) {
            m->elapsed_us = now - m->start_us;
            m->end_z = z;
            m->active = false;
            m->done = true;
        }
    } else if (!m->done && m->previous_z > 34000000 && z <= 34000000 && z > 33100000) {
        m->start_z = z;
        m->start_us = now;
        m->active = true;
    }
    m->previous_z = z;
}
