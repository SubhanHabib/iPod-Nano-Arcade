#include "audio.h"

/* The sink consumes or copies a block before it returns. Sample count always
   means stereo pairs. Muting leaves the guest's sound hardware and timing live. */
/* Platforms supply the consumer at app start. The stock SDK has no PCM
   consumer. Keep the functions addressable for the simulator adapter. */
__attribute__((noinline)) void nano_platform_pcm(const int16_t *p, unsigned n, unsigned rate) {
    (void)p; (void)n; (void)rate;
    __asm__ volatile ("" ::: "memory");
}
static nano_pcm_sink_t output = nano_platform_pcm;
bool nano_sound_on = true;
void nano_audio_set_sink(nano_pcm_sink_t sink) { output = sink; }
void nano_audio_enable(bool enabled) { nano_sound_on = enabled; }
void nano_audio_samples(const int16_t *stereo, unsigned frames, unsigned rate) {
    if (nano_sound_on && output && frames)
        output(stereo, frames, rate);
}
