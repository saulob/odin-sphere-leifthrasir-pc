/* Reports how a Refined shop sale went, and a sale screen that stops answering. It only reads the game's memory. */
#ifndef OSL_SHOP_WATCH_H
#define OSL_SHOP_WATCH_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* scePad buttons: the four face buttons are the shop's commands, the touchpad swaps Ring and Bag. */
#define OSL_SHOP_COMMANDS 0xf000u
#define OSL_SHOP_SWAP 0x100000u
#define OSL_SHOP_STALL_PRESSES 6
#define OSL_SHOP_STALL_MS 5000
#define OSL_SHOP_MAX_LINES 60 /* of sales; stalls have their own limit, so a long session cannot hide one */
#define OSL_SHOP_MAX_STALLS 5

/* Copies `size` bytes of guest memory; 0 when they cannot be read. */
typedef int (*OslShopRead)(uint64_t address, void *out, size_t size);

typedef struct {
    int32_t vendor, vendor_pages, sell, sell_step, count, total, dialog, message, player, gold;
} OslShopProgress;

typedef struct {
    OslShopProgress last;
    uint64_t changed_ms;
    uint32_t held;
    int armed, picking, asking, stalled, stalls, presses, swaps, lines, asked_count, asked_total, asked_gold;
} OslShopWatch;

/* The image offset of the pointer the shop hangs from, or 0 with `error` set unless the original sale routine is there
 * exactly once. */
uint64_t osl_shop_find(const unsigned char *image, uint64_t size, char *error, size_t error_size);
/* One pad read. Returns 1 with `line` set when there is something to log. */
int osl_shop_watch_step(OslShopWatch *watch, OslShopRead read, uint64_t root, uint32_t buttons, uint64_t now_ms,
                        char *line, size_t line_size);

#ifdef __cplusplus
}
#endif

#endif
