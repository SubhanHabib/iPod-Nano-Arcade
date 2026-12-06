#include "battery.h"
#include "hb_sdk.h"
#include <string.h>

static uint32_t hash(const uint8_t *p, size_t n) {
    uint32_t h = 2166136261u;
    while (n--)
        h = (h ^ *p++) * 16777619u;
    return h;
}
static char save_path[] = "/Data/NanoArcade/00000000-0.sav";
static uint32_t generation;
static int current_slot = 1;
static size_t save_size;
static uint32_t saved_checksum;
static uint8_t *battery;
static struct {
    uint32_t sequence, checksum;
    uint8_t bytes[];
} *snapshot;

static uint32_t cart_hash;
uint32_t nano_battery_cart_id(void) { return cart_hash; }
void nano_battery_key(uint32_t key) {
    cart_hash = key;
    for (unsigned i = 0; i < 8; ++i)
        save_path[sizeof("/Data/NanoArcade/") - 1 + i] = "0123456789abcdef"[(key >> (28 - 4 * i)) & 15];
}

void nano_battery_identify(const uint8_t *cart, size_t length) {
    nano_battery_key(hash(cart, length));
}

static void select_slot(int slot) { save_path[sizeof(save_path) - 6] = '0' + slot; }

void nano_battery_open(uint8_t *data, size_t size, void *scratch, size_t scratch_bytes) {
    battery = data;
    save_size = size;
    snapshot = scratch;
    if (!battery || !snapshot || !size || scratch_bytes < sizeof(*snapshot) || size > scratch_bytes - sizeof(*snapshot)) {
        save_size = 0;
        return;
    }
    generation = 0;
    current_slot = 1;
    for (int i = 0; i < 2; ++i) {
        select_slot(i);
        size_t n = save_size + 8;
        if (hb_fs_size(save_path) != n || hb_fs_read(save_path, snapshot, n) != n)
            continue;
        if (snapshot->checksum != hash(snapshot->bytes, save_size) || !snapshot->sequence)
            continue;
        if (!generation || (int32_t)(snapshot->sequence - generation) > 0) {
            generation = snapshot->sequence;
            current_slot = i;
            memcpy(battery, snapshot->bytes, save_size);
        }
    }
    saved_checksum = hash(battery, save_size);
}

bool nano_battery_flush(void) {
    return !save_size || hash(battery, save_size) == saved_checksum || nano_battery_write();
}

bool nano_battery_write(void) {
    if (!save_size || !hb_fs_mkdir("/Data/NanoArcade"))
        return false;
    memcpy(snapshot->bytes, battery, save_size);
    snapshot->checksum = hash(snapshot->bytes, save_size);
    snapshot->sequence = generation + 1;
    if (!snapshot->sequence)
        snapshot->sequence = 1;
    select_slot(1 - current_slot);
    if (!hb_fs_write(save_path, snapshot, save_size + 8))
        return false;
    generation = snapshot->sequence;
    saved_checksum = snapshot->checksum;
    current_slot = 1 - current_slot;
    return true;
}
