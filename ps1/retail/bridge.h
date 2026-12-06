#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef NANO_BEACH_TEST
bool beach_restore(void);
unsigned beach_pad(void);
void beach_present(bool changed);
bool beach_finished(void);
const char *beach_result_title(void);
const char *beach_result_status(void);
bool beach_video_changed(void);
#endif
bool retail_media_ready(void);
bool retail_media_error(void);
bool retail_init_arena(const char *path);
bool retail_next_frame(unsigned pad);
bool retail_start_on_stack(const char *path);
bool retail_step_on_stack(unsigned pad);
int nano_frame_pending(void);
bool retail_boot(const char *path);
void retail_step(unsigned pad);
uint16_t *retail_pixels(void);
void *demo_vram(void);
size_t retail_failed_request(void);
uint32_t retail_failure_largest(void);
uint32_t retail_failure_free(void);
uint32_t retail_heap_blocks(void), retail_heap_bytes(void), retail_heap_peak(void), retail_heap_largest_request(void);
uint32_t retail_small_used(void), retail_small_size(void), retail_native_bytes(void), retail_pages_bytes(void);
unsigned retail_period(void);
unsigned retail_video_frames(void);
bool retail_has_picture(void);
uint8_t *retail_card_data(void);
void retail_close_card(void);
