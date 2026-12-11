/* tilt.h -- tilt steering from the iPod nano 7G accelerometer (header only).
 *
 *   int  tilt_lr(int portrait);  -1 = tilted left, +1 = right, 0 = level, no
 *                                sensor or an older kernel. Call once a frame.
 *   void tilt_center(void);      take the way the iPod is held now as level
 *                                (call when Tilt steering is switched on, when
 *                                the game resumes from the menu, and when the
 *                                screen orientation changes).
 *
 * Needs the NanoOS SDK's nano_tilt() (nano_app.h, kernel API v32: accel.c,
 * the LIS3DH). Readings are milli-g in NanoApps' hb_accel frame: X towards
 * the right edge and Y towards Home as held in portrait, Z out of the
 * screen, face up z = +1000. "Right" is the right-hand side as the player
 * sees the screen: portrait (Home at the bottom) -x, landscape with Home on
 * the right -y, landscape with Home on the left +y (tilt_lr_orient()).
 *
 * The centre belongs to one orientation: a call for another orientation than
 * the one it was taken in takes a new centre from that sample (and answers
 * level), so a centre taken in landscape (x about +-1000 mg there) is never
 * used for portrait, where it would read as a full tilt to one side. A centre
 * is only taken from a fresh sample (TILT_FRESH_US, two new samples) held the
 * way the game is shown (TILT_CENTER_MAX_MG): until then the answer is level.
 *
 * The decision uses the sideways component minus the centre's: right/left
 * once it passes sin 15 deg (259 mg), back to level below sin 10 deg (174 mg)
 * so it does not flicker at the edge. Without tilt_center() the centre is
 * flat (0). Each call costs one nano_tilt() call (at most ~0.15 ms of bus
 * work, usually far less) and a few compares; a new sample arrives at most
 * every 10 ms, between those the last one is reused.
 *
 * Define TILT_INVERT 1 before including (or set tilt_invert = 1) if right and
 * left come out swapped on the device. */
#ifndef NANO_GAMEKIT_TILT_H
#define NANO_GAMEKIT_TILT_H
#include <stdint.h>
#include "nano_app.h"

#ifndef TILT_ON_MG
#define TILT_ON_MG 259     /* sin 15 deg */
#endif
#ifndef TILT_OFF_MG
#define TILT_OFF_MG 174    /* sin 10 deg */
#endif
#ifndef TILT_INVERT
#define TILT_INVERT 0
#endif

static int16_t tilt_cx, tilt_cy;               /* centre (milli-g) */
static int8_t tilt_state;                      /* last answer: -1, 0, +1 */
static uint8_t tilt_want_center;               /* centre on the next good sample */
static uint8_t tilt_corient = 0xff;            /* the orientation the centre was taken in */
static uint8_t tilt_invert = TILT_INVERT;
static uint8_t tilt_skip;                      /* older kernels: samples to drop before centring */

/* nano_tilt() answers with the newest complete sample however old it is. After the pause menu
 * (no calls for seconds) that is the last one read before it, so a centre taken from it is the
 * old orientation's: after switching landscape to portrait the sideways reading then sits about
 * 1000 mg off and steering is stuck. The centre waits for a sample younger than this. */
#ifndef TILT_FRESH_US
#define TILT_FRESH_US 30000u
#endif
/* A fresh timestamp alone was not enough on the device: after the switch from landscape the
 * first new reading could still be the landscape one, so steering stuck right. Now the centre
 * also waits for two new samples and is only taken while the iPod is held the way the game is
 * shown: the sideways axis at most this far from level (about 37 degrees). A landscape reading
 * in portrait (or the other way round) is about 1000 mg there, so it can never become the
 * centre; until a good sample comes the answer is level. */
#ifndef TILT_CENTER_MAX_MG
#define TILT_CENTER_MAX_MG 600
#endif

/* The centre is taken from the next sample that arrives (in the orientation that asks for it);
 * until then the answer is level. */
static uint32_t tilt_seq0;                     /* the kernel's sample count when the centre was asked for */
static inline void tilt_center(void) {
    tilt_state = 0; tilt_want_center = 1; tilt_skip = 4;
    const uint32_t *info = nano_tilt_info();   /* word 1: samples read since boot */
    tilt_seq0 = info ? info[1] : 0;
}

/* The sideways reading towards the player's right, centre taken off (milli-g), for orient:
 * NANO_ORIENT_PORTRAIT (Home at the bottom: x, roll about the long axis), NANO_ORIENT_LANDSCAPE
 * (Home right: -y) or NANO_ORIENT_LANDSCAPE_LEFT (Home left: +y). Returns nano_tilt()'s code:
 * 0 a sample (*right set), -2 no accelerometer, other no sample yet. */
static inline int tilt_right(uint32_t orient, int32_t *right) {
    int16_t x, y, z;
    int r = nano_tilt(&x, &y, &z);
    if (r) return r;
    if (orient != tilt_corient && !tilt_want_center) tilt_center();
    if (tilt_want_center) {
        const uint32_t *info = nano_tilt_info();   /* word 1: samples read; word 9: this one's age, us */
        int32_t side = orient == NANO_ORIENT_PORTRAIT ? x : y;
        int ok = info ? info[9] <= TILT_FRESH_US && info[1] - tilt_seq0 >= 2u : tilt_skip == 0;
        if (side > TILT_CENTER_MAX_MG || side < -TILT_CENTER_MAX_MG) ok = 0;
        if (!ok) { if (tilt_skip) --tilt_skip; return -1; }
        tilt_cx = x; tilt_cy = y; tilt_corient = (uint8_t)orient; tilt_want_center = 0;
    }
    int32_t dx = (int32_t)x - tilt_cx, dy = (int32_t)y - tilt_cy;
    int32_t v = orient == NANO_ORIENT_PORTRAIT ? -dx : orient == NANO_ORIENT_LANDSCAPE_LEFT ? dy : -dy;
    *right = tilt_invert ? -v : v;
    return 0;
}

/* orient: NANO_ORIENT_PORTRAIT, NANO_ORIENT_LANDSCAPE (Home right) or
 * NANO_ORIENT_LANDSCAPE_LEFT (Home left). */
static inline int tilt_lr_orient(uint32_t orient) {
    int32_t right;
    int r = tilt_right(orient, &right);
    if (r == -2) return tilt_state = 0;        /* no accelerometer */
    if (r) return tilt_state;                  /* no sample yet: keep the last answer */
    int32_t keep = tilt_state > 0 ? right : -right;   /* towards the side held now */
    if (tilt_state && keep >= TILT_OFF_MG) return tilt_state;
    tilt_state = right >= TILT_ON_MG ? 1 : right <= -TILT_ON_MG ? -1 : 0;
    return tilt_state;
}

static inline int tilt_lr(int portrait) {
    return tilt_lr_orient(portrait ? NANO_ORIENT_PORTRAIT : NANO_ORIENT_LANDSCAPE);
}
#endif
