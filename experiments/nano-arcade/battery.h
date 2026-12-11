#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void nano_battery_identify(const uint8_t *cart, size_t length);
/* Supply a 32-bit-aligned scratch record with an eight-byte header. */
void nano_battery_open(uint8_t *data, size_t size, void *scratch, size_t scratch_bytes);
bool nano_battery_write(void);

void nano_battery_key(uint32_t key);
bool nano_battery_flush(void);
uint32_t nano_battery_cart_id(void);
