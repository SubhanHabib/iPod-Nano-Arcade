#ifndef NANOOS_ACCEL_H
#define NANOOS_ACCEL_H
#include <stdint.h>
/* The nano 7G accelerometer: ST LIS3DH, I2C1 (0x3c900000) 7-bit 0x18
 * (NanoEmu docs/research/accel.md: RetailOS probes WHO_AM_I 0x0f = 0x33).
 * accel.c drives the shared bus without blocking: each accel_read() call
 * advances the current transfer for at most ACCEL_BUDGET_US and returns the
 * newest complete sample, so a sample is assembled over a few calls (call
 * it once a frame, or more often while idle for less lag).
 *
 * accel_read: xyz in milli-g in RetailOS's frame (what hb_accel_read_milli_g
 * gives NanoApps): chip X, chip Y, chip Z negated: lying face up reads
 * z = +1000; X towards the portrait right edge, Y towards Home. 0 = a
 * sample (possibly from an earlier call), -1 = none yet, -2 = no LIS3DH
 * answered (given up after several tries; xyz untouched). */
int accel_read(int16_t xyz[3]);
/* Diagnostics (ACCEL_INFO_* words): see accel.c */
#define ACCEL_INFO_WORDS 12u
const uint32_t *accel_info(void);
/* input.c (start of every PMU transfer) and bt.c call this before they use
 * I2C1: an accelerometer transfer in flight is finished first (blocking,
 * bounded), so the two never interleave on the bus. */
void accel_i2c_yield(void);
#endif
