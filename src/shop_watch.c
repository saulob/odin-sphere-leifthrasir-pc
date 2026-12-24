#include "shop_watch.h"

#include <stdio.h>
#include <string.h>

/* Refined's sale routine: its start and, at CREDIT, where it adds the total to the player's gold. */
static const char sale_start[] =
    "55 48 89 e5 41 57 41 56 41 55 41 54 53 50 49 89 fd e8 ?? ?? ?? ?? 48 89 c7 e8 ?? ?? ?? ?? 49 89 c6 4d 85 f6 0f 84 "
    "?? ?? ?? ?? 4d 8b a6 b0 02 00 00 4d 85 e4 0f 84 ?? ?? ?? ?? be 01 00 00 00 4c 89 ef";
static const char sale_credit[] =
    "e8 ?? ?? ?? ?? 48 8b 80 70 01 00 00 48 85 c0 74 32 8b 90 ac 03 00 00 31 c9 41 03 94 24 28 03 00 00 78 0e";
static const char ui_getter[] = "48 8d 05 ?? ?? ?? ?? 48 8b 00 48 8b 80 30 01 00 00 c3";
static const char game_getter[] = "48 8d 05 ?? ?? ?? ?? 48 8b 00 48 8b 80 f8 00 00 00 c3";
enum { UI_CALL = 0x11, CREDIT = 0x168, SALE_BYTES = 0x2ba };

enum {
    ROOT_GAME = 0xf8, ROOT_UI = 0x130, UI_SLOT = 0x80, SLOT_BYTES = 0x20, SLOT_INVENTORY = 5, SLOT_MESSAGE = 8,
    SLOT_YES_NO = 0xa, SLOT_VENDOR = 0x17, GAME_PLAYER = 0x170, PLAYER_GOLD = 0x3ac, PLAYER_STATE = 0x4cc,
    STATE = 0x5c, STEP = 0x5e, MESSAGE_MODAL = 0x7e4, VENDOR_PAGE = 0x2b0, VENDOR_PAGES = 3, PAGE_BYTES = 0x20,
    VENDOR_SELL = 0x310, VENDOR_TOTAL = 0x328, SELL_COUNT = 0x2cc, SELL_ASKING = 5, PLAYER_FREE = 7,
};

static int hex(char c) { return c <= '9' ? c - '0' : c - 'a' + 10; }

static int matches(const unsigned char *image, uint64_t size, uint64_t at, const char *pattern) {
    for (const char *p = pattern; *p; p += p[2] ? 3 : 2, ++at) {
        if (at >= size) return 0;
        if (*p != '?' && image[at] != (hex(p[0]) << 4 | hex(p[1]))) return 0;
    }
    return 1;
}

static uint64_t relative(const unsigned char *image, uint64_t next) {
    int32_t delta;
    memcpy(&delta, image + next - 4, 4);
    return next + (uint64_t)(int64_t)delta;
}

/* The pointer a getter called at `call` starts from, or 0. */
static uint64_t root_of(const unsigned char *image, uint64_t size, uint64_t call, const char *getter) {
    const uint64_t at = relative(image, call + 5);
    if (at >= size || !matches(image, size, at, getter)) return 0;
    const uint64_t root = relative(image, at + 7);
    return size >= 8 && root <= size - 8 ? root : 0;
}

uint64_t osl_shop_find(const unsigned char *image, uint64_t size, char *error, size_t error_size) {
    uint64_t found = 0;
    int count = 0;
    for (uint64_t at = 0; at + SALE_BYTES <= size; ++at) {
        const unsigned char *next = memchr(image + at, 0x55, (size_t)(size - SALE_BYTES - at + 1));
        if (!next) break;
        at = (uint64_t)(next - image);
        if (matches(image, size, at, sale_start) && matches(image, size, at + CREDIT, sale_credit)) found = at, ++count;
    }
    if (count != 1) {
        snprintf(error, error_size, "the sale routine was found %d times", count);
        return 0;
    }
    const uint64_t root = root_of(image, size, found + UI_CALL, ui_getter);
    if (!root || root != root_of(image, size, found + CREDIT, game_getter)) {
        snprintf(error, error_size, "the sale routine uses other objects");
        return 0;
    }
    return root;
}

typedef struct { OslShopRead read; int ok; } Reader;

static uint64_t pointer(Reader *r, uint64_t at) {
    uint64_t value = 0;
    if (!at || !r->read(at, &value, sizeof(value))) r->ok = 0, value = 0;
    return value;
}
static int32_t number(Reader *r, uint64_t at) {
    int32_t value = 0;
    if (!r->read(at, &value, sizeof(value))) r->ok = 0, value = 0;
    return value;
}
static int32_t state(Reader *r, uint64_t object, int field) {
    uint16_t value = 0;
    if (!object) return -1;
    if (!r->read(object + field, &value, sizeof(value))) r->ok = 0;
    return value;
}

typedef struct { uint64_t ui, vendor, sell, inventory; } Shop;

/* With nothing on sale the total is only the price under the cursor, which swapping Ring and Bag changes. */
static int answered(OslShopProgress before, OslShopProgress now) {
    if (!before.count && !now.count) before.total = now.total;
    return memcmp(&before, &now, sizeof(now)) != 0;
}

static int progress(Reader *r, uint64_t root, OslShopProgress *out, Shop *shop) {
    const uint64_t base = pointer(r, root);
    if (!r->ok || !base) return 0;
    shop->ui = pointer(r, base + ROOT_UI);
    const uint64_t game = pointer(r, base + ROOT_GAME);
    if (!r->ok || !shop->ui || !game) return 0;
    const uint64_t player = pointer(r, game + GAME_PLAYER);
    const uint64_t slots = shop->ui + UI_SLOT;
    shop->vendor = pointer(r, slots + SLOT_VENDOR * SLOT_BYTES);
    if (!r->ok || !player) return 0;
    out->player = state(r, player, PLAYER_STATE);
    out->gold = number(r, player + PLAYER_GOLD);
    out->vendor = state(r, shop->vendor, STATE);
    out->sell = out->sell_step = out->dialog = out->message = -1;
    if (!shop->vendor) return r->ok;
    for (int i = 0; i < VENDOR_PAGES; ++i)
        out->vendor_pages = out->vendor_pages * 16 +
                            (state(r, pointer(r, shop->vendor + VENDOR_PAGE + i * PAGE_BYTES), STATE) & 15);
    shop->sell = pointer(r, shop->vendor + VENDOR_SELL);
    out->total = number(r, shop->vendor + VENDOR_TOTAL);
    out->sell = state(r, shop->sell, STATE);
    out->sell_step = state(r, shop->sell, STEP);
    if (shop->sell) out->count = number(r, shop->sell + SELL_COUNT);
    out->dialog = state(r, pointer(r, slots + SLOT_YES_NO * SLOT_BYTES), STATE);
    const uint64_t message = pointer(r, slots + SLOT_MESSAGE * SLOT_BYTES);
    if (message) out->message = number(r, message + MESSAGE_MODAL) & 0xff;
    shop->inventory = pointer(r, slots + SLOT_INVENTORY * SLOT_BYTES);
    return r->ok;
}

static void describe_stall(Reader *r, const OslShopWatch *w, const Shop *shop, uint64_t ms, char *line, size_t size) {
    const OslShopProgress *p = &w->last;
    const uint64_t inventory = shop->inventory, list = inventory ? pointer(r, inventory + 0x2b0) : 0;
    snprintf(line, size,
             "Shop: no answer to %d commands in %llu ms (%d view swaps): vendor %d/%03x, sale %d.%d, items %d, total %d, "
             "dialog %d, message %d, player %02x, inventory %d.%d input %04x, list %s %d.%d flags %x",
             w->presses, (unsigned long long)ms, w->swaps, p->vendor, (unsigned)p->vendor_pages, p->sell, p->sell_step, p->count,
             p->total, p->dialog, p->message, (unsigned)p->player, state(r, inventory, STATE), state(r, inventory, STEP),
             (unsigned)state(r, inventory, 0x389) & 0xffffu,
             !list ? "none" : list == pointer(r, inventory + 0x2d0) ? "bag" : list == pointer(r, inventory + 0x2c8) ? "ring" : "other",
             state(r, list, STATE), state(r, list, STEP), list ? (unsigned)number(r, list + 0x50) : 0u);
}

int osl_shop_watch_step(OslShopWatch *w, OslShopRead read, uint64_t root, uint32_t buttons, uint64_t now_ms, char *line,
                        size_t line_size) {
    const uint32_t pressed = buttons & ~w->held;
    w->held = buttons;
    Reader r = {read, 1};
    OslShopProgress now = {0};
    Shop shop = {0};
    if (!progress(&r, root, &now, &shop)) return 0;
    if (!w->armed && now.sell != SELL_ASKING && !now.count) return 0;

    int said = 0;
    if (now.sell == SELL_ASKING && !w->asking) {
        w->armed = w->asking = 1;
        w->asked_count = now.count;
        w->asked_total = now.total;
        w->asked_gold = now.gold;
        snprintf(line, line_size, "Shop: sale asked: %s, items %d, total %d", now.count ? "bulk" : "single", now.count, now.total);
        said = 1;
    } else if (now.sell != SELL_ASKING && w->asking) {
        w->asking = 0;
        snprintf(line, line_size, "Shop: sale %s: items %d, total %d, gold %+d, items left on sale %d",
                 now.gold != w->asked_gold || now.count < w->asked_count ? "done" : "not made", w->asked_count, w->asked_total,
                 now.gold - w->asked_gold, now.count);
        said = 1;
    } else if (now.count && !w->picking) {
        w->armed = 1;
        snprintf(line, line_size, "Shop: bulk sale started");
        said = 1;
    } else if (!shop.vendor && now.player == PLAYER_FREE) {
        w->armed = 0;
        snprintf(line, line_size, "Shop: left");
        said = 1;
    }

    w->picking = now.count > 0;
    if (said && w->lines++ >= OSL_SHOP_MAX_LINES) said = 0;

    const int moved = answered(w->last, now);
    w->last = now;
    if (moved) {
        w->changed_ms = now_ms;
        w->presses = w->swaps = w->stalled = 0;
    } else {
        w->presses += (pressed & OSL_SHOP_COMMANDS) != 0;
        w->swaps += (pressed & OSL_SHOP_SWAP) != 0;
        if (!w->stalled && w->stalls < OSL_SHOP_MAX_STALLS && w->presses >= OSL_SHOP_STALL_PRESSES && now_ms - w->changed_ms >= OSL_SHOP_STALL_MS) {
            w->stalled = 1;
            ++w->stalls;
            describe_stall(&r, w, &shop, now_ms - w->changed_ms, line, line_size);
            said = 1;
        }
    }
    return said;
}
