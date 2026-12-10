/* Accelerometer (ST LIS3DH) on I2C1, slave 0x18 (0x30 write / 0x31 read).
 *
 * Evidence (NanoEmu docs/research/accel.md, nano7_accel.c, snap6 RE):
 * RetailOS probes WHO_AM_I (0x0f) = 0x33 at 0x08147ff0 (a Bosch BMA250 is
 * the alternate part: CHIP_ID reg 0 = 3; not handled here) and runs it at
 * CTRL1 0x57 (100 Hz, X/Y/Z), +-4 g, FIFO stream mode with watermark 5,
 * draining the FIFO from the PMU event. Its sample (0x08a91e50, what
 * NanoApps' hb_accel_read_milli_g reads) is chip X, chip Y and chip Z
 * negated: face up reads +1 g.
 *
 * NanoOS nobody drains the FIFO, and in FIFO mode OUT_* return its OLDEST
 * entry (up to 32 samples = 320 ms old), so set-up puts the FIFO in bypass:
 * OUT_* are then the newest sample. Set-up: CTRL5 (0x24) = 0 (FIFO off),
 * FIFO_CTRL (0x2e) = 0 (bypass), CTRL4 (0x23) = 0x98 (block data update,
 * +-4 g, high resolution: 1 g = 0x2000 left-justified), CTRL1 (0x20) =
 * 0x57. CTRL3 (interrupt routing) is left as RetailOS set it. Leaving
 * NanoOS is a reset into RetailOS, which writes its own set-up again.
 *
 * The bus: input.c's polled sequence (RetailOS's IRAM driver order), but as
 * a state machine that never waits for the bus: on the device each START is
 * preceded by a 1 ms "bus free" wait that never ends early, and a byte takes
 * ~90 us (100 kHz), so one blocking 6-byte read would cost ~3 ms. Here
 * accel_read() spends at most ACCEL_BUDGET_US per call moving the transfer
 * on (spinning only on a byte or STOP already under way) and returns the
 * newest complete sample. A sample is two transfers (register pointer 0xa8
 * = OUT_X_L with auto-increment, STOP; then 6 bytes read, the last NACKed,
 * STOP), about 9 byte times plus two STOPs and the gaps, spread over the
 * calls. input.c / bt.c call accel_i2c_yield() before every transfer of
 * theirs: a transfer of ours in flight is finished first (bounded), and
 * ours waits FOREIGN_US after theirs started.
 *
 * accel_info() words:
 *   0  WHO_AM_I | state << 8 (0 probe, 1..4 set-up, 5 sampling, 6 absent)
 *      | bus state << 16
 *   1  samples completed      2  address/data NACKs    3  byte timeouts
 *   4  STOPs never done (controller re-initialised)    5  yields that had
 *      to finish our transfer 6  accel_read calls
 *   7  cost of the last accel_read call, us            8  most, us
 *   9  age of the returned sample, us                 10  time the last
 *      sample took to assemble (first START to last STOP), us
 *  11  'ACC1' */
#include "accel.h"
#include "timer.h"

#define I2C(o) (*(volatile uint32_t *)(0x3c900000u + (o)))
#define CLKCON(o) (*(volatile uint32_t *)(0x3c500000u + (o)))
#define BYTE_DONE 0x100u
#define STOP_DONE 0x2000u
#define ACCEL_BUDGET_US 150u   /* per accel_read call */
#define GAP_US 50u             /* STOP done -> next START (input.c I2C_GAP_US) */
#define FREE_US 1000u          /* bus-free (IICSTAT bit5) never clears on the device: wait this */
#define FOREIGN_US 3000u       /* after input.c / bt.c started a transfer */
#define BYTE_US 5000u          /* input.c I2C_BYTE_US */
#define STOP_RETRY_US 1000u    /* STOP re-issued every ms ... */
#define STOP_TRIES 4u          /* ... then the controller is re-initialised */
#define SAMPLE_US 10000u       /* 100 Hz output data rate */
#define BACKOFF_US 20000u      /* after a failed transfer */
#define PROBE_TRIES 30u        /* failed WHO_AM_I reads before "absent" */
#define YIELD_US 10000u

enum { B_IDLE, B_ADDR, B_TX, B_RX, B_STOP };
enum { P_PROBE, P_CFG0, P_SAMPLE = P_CFG0 + 4, P_ABSENT };
static const uint8_t cfg[4][2] = {{0x24, 0x00}, {0x2e, 0x00}, {0x23, 0x98}, {0x20, 0x57}};

static uint8_t bst, phase, xfer, idx, nbytes, failed, inited, yielding, stop_tries, probe_fails;
static uint8_t tx[2], buf[6];
static uint32_t t_mark, t_stop, t_foreign, t_next, t_sample0, t_have;
static int16_t sample[3];
static int have;
static uint32_t info[ACCEL_INFO_WORDS];

static void ungate(void) {   /* input.c i2c_ungate: gate 0x27 on, never off */
    CLKCON(0x4c) &= ~0x40u;
    CLKCON(0x6c) &= ~0x1000u;
    __asm__ volatile("dsb sy" ::: "memory");
}
static void ctl_init(void) {   /* input.c i2c_init (RetailOS 0x080017b4) */
    ungate();
    I2C(0x08) = 0x40; I2C(0x14) = 1; I2C(0x18) = 0;
    I2C(0x04) = 0x80; I2C(0x00) = 0; I2C(0x04) = 0; I2C(0x0c) = 0x40;
    I2C(0x00) = 0x181; I2C(0x04) = 0x10; I2C(0x28) = 0;
    I2C(0x20) = BYTE_DONE | STOP_DONE;
}
static void resume(uint32_t ack) {   /* input.c resume_ack: 0x80 ACK, 0 NACK */
    I2C(0x00) = (I2C(0x00) & ~0x90u) | ack;
    I2C(0x20) = BYTE_DONE;
    I2C(0x00) = I2C(0x00);
}
static int byte_done(void) { return (I2C(0x20) & BYTE_DONE) || !(I2C(0x04) & 0x20u); }
static int stop_done(void) { return (I2C(0x20) & STOP_DONE) || !(I2C(0x04) & 0x20u); }
/* a register read (pointer write, then the read) rather than a register write */
static int reading(void) { return phase == P_PROBE || phase == P_SAMPLE; }

static void stop_issue(uint32_t now) {
    I2C(0x04) = xfer && reading() ? 0x90u : 0xd0u;
    resume(0x80u);
    t_mark = now;
}
static void stop_begin(uint32_t now) {
    I2C(0x20) = STOP_DONE;
    I2C(0x00) |= STOP_DONE;
    stop_tries = 0;
    bst = B_STOP;
    stop_issue(now);
}
static void fail(uint32_t now, unsigned what) {
    ++info[what];
    failed = 1;
    stop_begin(now);
}
/* a transfer ended (STOP done, or given up): what comes next */
static void xfer_end(uint32_t now) {
    bst = B_IDLE;
    t_stop = now;
    if (failed) {
        failed = 0;
        xfer = 0;
        t_next = now + BACKOFF_US;
        if (phase == P_PROBE && ++probe_fails >= PROBE_TRIES) phase = P_ABSENT;
        return;
    }
    if (reading() && xfer == 0) { xfer = 1; return; }   /* pointer set: now the read */
    xfer = 0;
    if (phase == P_PROBE) {
        info[0] = buf[0];
        if (buf[0] == 0x33u) phase = P_CFG0;
        else { t_next = now + BACKOFF_US; if (++probe_fails >= PROBE_TRIES) phase = P_ABSENT; }
    } else if (phase < P_SAMPLE) {
        ++phase;
        t_next = now;
    } else {
        for (unsigned i = 0; i < 3; ++i) {
            int32_t raw = (int16_t)(buf[2 * i] | buf[2 * i + 1] << 8);
            int32_t mg = (raw * 125) >> 10;                  /* 8192 per g at +-4 g */
            sample[i] = (int16_t)(i == 2 ? -mg : mg);         /* RetailOS's frame */
        }
        have = 1;
        t_have = now;
        ++info[1];
        info[10] = now - t_sample0;
        t_next = t_sample0 + SAMPLE_US;
    }
}
/* START + address, as input.c start() (IICCON 0x181: pending clear, no
 * STOP event) */
static void xfer_begin(uint32_t now) {
    int rd = reading() && xfer;
    if (phase == P_SAMPLE && !xfer) t_sample0 = now;
    if (phase == P_PROBE) tx[0] = 0x0f;
    else if (phase == P_SAMPLE) tx[0] = 0xa8;              /* OUT_X_L, auto-increment */
    else { tx[0] = cfg[phase - P_CFG0][0]; tx[1] = cfg[phase - P_CFG0][1]; }
    nbytes = rd ? (phase == P_SAMPLE ? 6 : 1) : (reading() ? 1 : 2);
    idx = 0;
    ungate();
    I2C(0x20) = BYTE_DONE | STOP_DONE;
    I2C(0x00) = 0x181u;
    I2C(0x04) = rd ? 0x90u : 0xd0u;
    I2C(0x0c) = rd ? 0x31u : 0x30u;
    I2C(0x04) = (rd ? 0x90u : 0xd0u) | 0x20u;
    bst = B_ADDR;
    t_mark = now;
}
/* one move; 0 = nothing to do until time passes, 1 = moved or a byte/STOP
 * is under way (worth spinning for) */
static int step(uint32_t now) {
    switch (bst) {
    case B_IDLE: {
        if (phase == P_ABSENT || (int32_t)(now - t_next) < 0) return 0;
        if (now - t_stop < GAP_US || now - t_foreign < FOREIGN_US) return 0;
        if (((I2C(0x04) & 0x20u) || I2C(0x10)) && now - t_stop < FREE_US) return 0;
        xfer_begin(now);
        return 1;
    }
    case B_ADDR: case B_TX: case B_RX:
        if (!byte_done()) {
            if (now - t_mark >= BYTE_US) fail(now, 3);
            return 1;
        }
        if (bst == B_RX) {
            buf[idx++] = (uint8_t)I2C(0x0c);
            if (idx < nbytes) { resume(idx + 1 < nbytes ? 0x80u : 0u); t_mark = now; }
            else stop_begin(now);
            return 1;
        }
        /* the ACK of an address or a written byte (the last one's ignored, as RetailOS) */
        if ((I2C(0x04) & 1u) && (bst == B_ADDR || idx < nbytes)) { fail(now, 2); return 1; }
        if (bst == B_ADDR && reading() && xfer) {           /* read: first byte, NACK if only one */
            bst = B_RX;
            resume(nbytes > 1 ? 0x80u : 0u);
        } else if (idx < nbytes) {
            bst = B_TX;
            I2C(0x0c) = tx[idx++];
            resume(0x80u);
        } else stop_begin(now);
        t_mark = now;
        return 1;
    case B_STOP:
        if (stop_done()) {
            I2C(0x00) &= ~0x2010u;
            I2C(0x20) = BYTE_DONE | STOP_DONE;
            I2C(0x00) = I2C(0x00);
            xfer_end(now);
            return 1;
        }
        if (now - t_mark >= STOP_RETRY_US) {
            if (++stop_tries >= STOP_TRIES) {
                ++info[4];
                ctl_init();
                failed = 1;
                xfer_end(now);
                return 0;
            }
            stop_issue(now);
        }
        return 1;
    }
    return 0;
}
static void init_once(uint32_t now) {
    if (inited) return;
    inited = 1;
    t_stop = t_foreign = now - FOREIGN_US;
    t_next = now;
    info[11] = 0x31434341u;   /* "ACC1" */
}
int accel_read(int16_t xyz[3]) {
    uint32_t t0 = USEC;
    init_once(t0);
    ++info[6];
    if (!yielding)
        for (uint32_t spins = 0, now = t0; now - t0 < ACCEL_BUDGET_US && spins < 100000u; ++spins, now = USEC)
            if (!step(now)) break;
    uint32_t t1 = USEC;
    info[7] = t1 - t0;
    if (info[7] > info[8]) info[8] = info[7];
    info[0] = (info[0] & 0xffu) | (uint32_t)phase << 8 | (uint32_t)bst << 16;
    if (phase == P_ABSENT && !have) return -2;
    if (!have) return -1;
    info[9] = t1 - t_have;
    xyz[0] = sample[0]; xyz[1] = sample[1]; xyz[2] = sample[2];
    return 0;
}
const uint32_t *accel_info(void) { return info; }
void accel_i2c_yield(void) {
    if (yielding) return;
    yielding = 1;
    if (bst != B_IDLE) {
        ++info[5];
        uint32_t t0 = USEC;
        for (uint32_t spins = 0; bst != B_IDLE; ++spins) {
            uint32_t now = USEC;
            if (now - t0 >= YIELD_US || spins >= YIELD_US * 64u) {
                ++info[4];
                ctl_init();
                failed = 1;
                xfer_end(now);
                break;
            }
            step(now);
        }
    }
    t_foreign = USEC;
    yielding = 0;
}
