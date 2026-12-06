#include "port.h"
#include "core.h"
#include "cpu.h"
#include "cpu_cp0.h"
#include "cpu_cp1.h"
#include "rsp.h"
#include "rsp_cp0.h"
#include "rsp_cp2.h"
#include "ai.h"
#include "vi.h"
#include "mi.h"
#include "rdp.h"
#include "pi.h"
#include "pif.h"
#include "si.h"
#include "memory.h"
#include <cstring>

#if defined(XTEINK_N64) && !defined(XTEINK_N64_REFERENCE_GFX)
namespace RSP { extern uint32_t programCounter; }
#endif

namespace Settings { int expansionPak = 0, texFilter = 0; }
namespace Core {
    bool cpuRunning, rspRunning;
    uint32_t globalCycles, romSize, saveSize;
    uint8_t *save;
    void writeSave(uint32_t, uint8_t) {} // This lab build exposes no cartridge save device.
}
unsigned n64_frames, n64_bank_count, n64_error;
#ifdef XTEINK_N64
uint16_t* n64_picture;
#else
uint16_t n64_picture[320 * 240];
#endif
uint8_t nano_zero[4096];

static constexpr unsigned bank_size = 65536, cart_page = 32768;
#if defined(XTEINK_N64) || defined(NANO_N64)
uint8_t *n64RamBanks[0x400000 / bank_size];
static auto& banks = n64RamBanks;
#else
static uint8_t *banks[0x400000 / bank_size];
#endif
#ifdef XTEINK_N64
static uint8_t (*cart)[cart_page];
#else
static uint8_t cart[2][cart_page];
#endif
static unsigned tags[2] = {~0u, ~0u};
static uint32_t cpu_time, rsp_time;
struct Event { void (*fn)(); uint32_t when; };
static Event events[128];
static unsigned event_count;

uint8_t *nano_ram(uint32_t addr, size_t size, bool write) {
    unsigned offset = addr % bank_size;
    if (addr >= 0x400000 || size > bank_size - offset) { n64_error = 3; return nullptr; }
    uint8_t *&bank = banks[addr / bank_size];
    if (!bank && write) {
        bank = (uint8_t *)n64_alloc(bank_size);
        if (!bank) { n64_error = 2; return nullptr; }
        memset(bank, 0, bank_size);
        ++n64_bank_count;
    }
    return bank ? bank + offset : nano_zero;
}

uint8_t *nano_rom(uint32_t addr, size_t size) {
    unsigned offset = addr % cart_page;
    if (addr >= Core::romSize || size > Core::romSize - addr || size > cart_page - offset)
        return nano_zero;
    unsigned page = addr / cart_page, slot = page % 2;
    if (tags[slot] != page) {
        unsigned count = Core::romSize - page * cart_page;
        if (count > cart_page) count = cart_page;
        if (!n64_read_at(page * cart_page, cart[slot], count)) { n64_error = 4; return nano_zero; }
        tags[slot] = page;
    }
    return cart[slot] + offset;
}

void Core::schedule(void (*fn)(), uint32_t after) {
    if (event_count == sizeof(events)/sizeof(*events)) { n64_error = 5; return; }
    unsigned i = event_count++;
    uint32_t when = globalCycles + after;
    while (i && events[i-1].when > when) { events[i] = events[i-1]; --i; }
    events[i] = {fn, when};
}

static void reset_cycles() {
    CPU_CP0::resetCycles();
    unsigned now = Core::globalCycles;
    for (unsigned i=0; i<event_count; ++i) events[i].when -= now;
    cpu_time = cpu_time > now ? cpu_time - now : 0;
    rsp_time = rsp_time > now ? rsp_time - now : 0;
    Core::globalCycles = 0;
    Core::schedule(reset_cycles, 0x7fffffffu);
}

void n64_step(unsigned budget) {
    while (budget && !n64_error && event_count) {
        unsigned now = Core::globalCycles;
        if (events[0].when <= now) {
            Event e = events[0];
            memmove(events, events+1, (--event_count) * sizeof(Event));
            e.fn();
            continue;
        }
        if (Core::cpuRunning && cpu_time <= now) { CPU::runOpcode(); cpu_time = now+2; }
        if (Core::rspRunning && rsp_time <= now) {
            unsigned elapsed = 0;
#if defined(XTEINK_N64) && !defined(XTEINK_N64_REFERENCE_GFX)
            if (!Core::cpuRunning && (RSP::programCounter & 0xfff) == 0x194) {
                unsigned available = events[0].when - now;
                elapsed = F3DEX2::tryDisplayCommand(available < budget ? available : budget);
            }
#endif
            if (!elapsed) { RSP::runOpcode(); elapsed = 3; }
            rsp_time = now + elapsed;
        }
        unsigned next = events[0].when;
        if (Core::cpuRunning && cpu_time < next) next = cpu_time;
        if (Core::rspRunning && rsp_time < next) next = rsp_time;
        unsigned delta = next-now;
        if (delta > budget) delta = budget;
        Core::globalCycles += delta;
        budget -= delta;
    }
}

void n64_keys(unsigned buttons, int x, int y) {
    for (int i=0; i<16; ++i) {
        if (buttons & (0x8000u >> i)) PIF::pressKey(i);
        else PIF::releaseKey(i);
    }
    PIF::setStick(x, y);
}

int n64_open() {
#ifdef XTEINK_N64
    cart=static_cast<uint8_t (*)[cart_page]>(n64_alloc(2*cart_page));
    n64_picture=static_cast<uint16_t*>(n64_alloc(320*240*sizeof(uint16_t)));
    if (!cart || !n64_picture) {n64_error=2; return 0;}
    Core::romSize=n64_cart_size();
    memset(n64_picture,0,320*240*sizeof(uint16_t));
#endif
    tags[0]=tags[1]=~0u;
    Core::romSize=n64_cart_size();
    if (Core::romSize < 4096 || Core::romSize > 64u*1024*1024 || memcmp(nano_rom(0,4),"\x80\x37\x12\x40",4)) return 0;
    Core::cpuRunning = true;
    Core::rspRunning = false;
    Core::schedule(reset_cycles, 0x7fffffffu);
    Memory::reset(); AI::reset(); CPU::reset(); CPU_CP0::reset(); CPU_CP1::reset();
    MI::reset(); PI::reset(); SI::reset(); VI::reset(); PIF::reset();
    RDP::reset(); RSP::reset(); RSP_CP0::reset(); RSP_CP2::reset();
    return !n64_error;
}

void n64_close() {
    for (auto &bank : banks) { if (bank) n64_free(bank); bank=nullptr; }
#ifdef XTEINK_N64
    n64_free(n64_picture); n64_picture=nullptr;
    n64_free(cart); cart=nullptr;
#endif
    n64_bank_count = 0;
}

namespace {
unsigned columnWidth;
uint16_t columns[320];

template<unsigned bytes>
uint16_t color(const uint8_t* p) {
    if (bytes == 4)
        return ((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3);
    uint32_t v = (uint32_t(p[0]) << 8) | p[1];
    return (v & 0xffc0) | ((v >> 1) & 31) | ((v >> 5) & 32);
}

template<unsigned bytes>
void scanRow(uint32_t row, unsigned width, uint16_t* dest) {
    unsigned offset = row % bank_size;
    if (offset + width * bytes <= bank_size) {
        const uint8_t* bank = banks[row / bank_size];
        if (!bank) { memset(dest, 0, 320 * sizeof(*dest)); return; }
        const uint8_t* p = bank + offset;
        if (width == 320) {
            for (unsigned x = 0; x < 320; ++x, p += bytes) dest[x] = color<bytes>(p);
        } else {
            for (unsigned x = 0; x < 320; ++x) dest[x] = color<bytes>(p + columns[x] * bytes);
        }
        return;
    }
    for (unsigned x = 0; x < 320; ++x) {
        uint32_t addr = row + columns[x] * bytes;
        uint8_t pixel[bytes];
        for (unsigned i = 0; i < bytes; ++i, ++addr) {
            const auto* bank = banks[addr / bank_size];
            pixel[i] = bank ? bank[addr % bank_size] : 0;
        }
        dest[x] = color<bytes>(pixel);
    }
}

void scanRows(unsigned bytes, uint32_t start, unsigned stride, unsigned width, unsigned height) {
    if (width != columnWidth) {
        for (unsigned x = 0; x < 320; ++x) columns[x] = x * width / 320;
        columnWidth = width;
    }
    for (unsigned y = 0; y < 240; ++y) {
        uint32_t row = start + (y * height / 240) * stride * bytes;
        if (bytes == 2) scanRow<2>(row, width, n64_picture+y*320);
        else scanRow<4>(row, width, n64_picture+y*320);
    }
}
}

#ifndef XTEINK_N64
void nano_scanout(uint32_t ctrl, uint32_t origin, uint32_t stride, uint32_t width, uint32_t height) {
    ++n64_frames;
    unsigned mode = ctrl & 3;
    unsigned start = origin & 0xffffff, bytes = mode == 2 ? 2 : 4;
    if (mode < 2 || !width || !height || !stride || width > 2048 || height > 1024 ||
        start >= 0x400000 || ((uint64_t)(height-1)*stride + width)*bytes > 0x400000-start) {
        memset(n64_picture,0,320*240*sizeof(uint16_t));
        return;
    }
    scanRows(bytes, start, stride, width, height);
}
#endif
