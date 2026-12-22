#include "osl_button_config.h"

#include <stdio.h>
#include <string.h>

/* The menu's selector: steps the button code, then tests it against the list of the row's action. */
static const uint8_t kSelector[] = {
    0x01, 0xc1, 0x83, 0xf9, 0x1a, 0x72, 0x1a, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x89, 0xca, 0xc1, 0xfa, 0x1f, 0x83, 0xe2, 0x34, 0x8d, 0x4c, 0x0a, 0xe6, 0x83, 0xf9, 0x19, 0x77,
    0xef, 0xbb, 0x01, 0x00, 0x00, 0x00, 0x89, 0xf2, 0xd3, 0xe3, 0x83, 0xfe, 0x0a, 0x77, 0xd1, 0x48,
    0x63, 0x14, 0x97, 0x48, 0x01, 0xfa, 0xff, 0xe2, 0xf7, 0xc3, 0xff, 0x00, 0x20, 0x00, 0x74, 0xc0,
    0xeb, 0x54, 0x83, 0xf9, 0x05, 0x77, 0xb9, 0xeb, 0x4d, 0x83, 0xf9, 0x06, 0x73, 0xb2, 0xeb, 0x46,
    0x83, 0xf9, 0x08, 0x73, 0xab, 0xeb, 0x3f, 0xf7, 0xc3, 0x00, 0xe0, 0x5f, 0x00, 0x74, 0xa1, 0xeb,
    0x35, 0xf7, 0xc3, 0x00, 0x1f, 0x1e, 0x00, 0x74, 0x97, 0xeb, 0x2b, 0xf6, 0xc3, 0xf0, 0x74, 0x90,
    0xeb, 0x24, 0xf7, 0xc3, 0x00, 0xe0, 0x9f, 0x00, 0x74, 0x86, 0xeb, 0x1a, 0xf7, 0xc3, 0x00, 0xe0,
    0x1f, 0x01, 0x0f, 0x84, 0x78, 0xff, 0xff, 0xff, 0xeb, 0x0c, 0xf7, 0xc3, 0xf0, 0x00, 0x20, 0x00,
    0x0f, 0x84, 0x6a, 0xff, 0xff, 0xff, 0x41, 0x89, 0x08,
};
enum { kEvadeList = 0x6d, kEvadeTest = kEvadeList - 2, kTableLoad = 0x1a, kEvadeRow = 5 };

/* The selector's jump table, loaded just before it, sends Evade's row to the list this patch changes. */
static int evade_row_uses_list(const unsigned char *image, uint64_t size, uint64_t selector) {
    static const uint8_t load[] = {0x48, 0x8d, 0x3d};
    int32_t rel, target;
    if (selector < kTableLoad || memcmp(image + selector - kTableLoad, load, sizeof(load))) return 0;
    memcpy(&rel, image + selector - kTableLoad + sizeof(load), sizeof(rel));
    const int64_t table = (int64_t)(selector - kTableLoad + sizeof(load) + sizeof(rel)) + rel;
    if (table < 0 || (uint64_t)table > size || size - (uint64_t)table < (kEvadeRow + 1) * sizeof(target)) return 0;
    memcpy(&target, image + table + kEvadeRow * sizeof(target), sizeof(target));
    return table + target == (int64_t)selector + kEvadeTest;
}

uint64_t osl_find_evade_buttons(const unsigned char *image, uint64_t size, char *error, size_t error_size) {
    uint64_t found = 0;
    int matches = 0;
    for (uint64_t at = 0; size >= sizeof(kSelector) && at <= size - sizeof(kSelector); ++at) {
        const unsigned char *next = memchr(image + at, kSelector[0], (size_t)(size - sizeof(kSelector) - at + 1));
        if (!next) break;
        at = (uint64_t)(next - image);
        if (memcmp(next, kSelector, sizeof(kSelector))) continue;
        found = at;
        ++matches;
    }
    if (matches != 1) {
        snprintf(error, error_size, "the Button Config selector was found %d times, expected once", matches);
        return 0;
    }
    if (!evade_row_uses_list(image, size, found)) {
        snprintf(error, error_size, "the Button Config selector does not read Evade's button list where expected");
        return 0;
    }
    return found + kEvadeList;
}

int osl_apply_evade_buttons(unsigned char *image, uint64_t size, char *error, size_t error_size) {
    const uint64_t site = osl_find_evade_buttons(image, size, error, error_size);
    if (!site) return 0;
    image[site] = OSL_EVADE_BUTTONS_WIDENED;
    return 1;
}
