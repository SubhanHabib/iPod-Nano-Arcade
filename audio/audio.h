#pragma once
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef void (*nano_pcm_sink_t)(const int16_t *stereo, unsigned frames, unsigned rate);
extern bool nano_sound_on;
void nano_platform_pcm(const int16_t *, unsigned, unsigned);
void nano_audio_set_sink(nano_pcm_sink_t sink);
void nano_audio_enable(bool enabled);
void nano_audio_samples(const int16_t *stereo, unsigned frames, unsigned rate);
#ifdef __cplusplus
}
#endif
