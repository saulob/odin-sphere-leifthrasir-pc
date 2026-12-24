// Refined's shop sale (osl-shop-tests): each local build's own sale screen, sale and inventory routines run in memory with
// the game's own state scheduler, and the sale watch reads the same objects. Only the interface around them is stood in.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "game_profile.h"
#include "osl_cheats.h"
#include "shop_watch.h"

namespace fs = std::filesystem;
using namespace osl;

namespace {

int g_checks = 0, g_failures = 0;
const char* g_label = "";

#define CHECK(condition)                                                                        \
    do {                                                                                        \
        ++g_checks;                                                                             \
        if (!(condition)) {                                                                     \
            ++g_failures;                                                                       \
            std::printf("FAIL %s:%d (%s): %s\n", __FILE__, __LINE__, g_label, #condition);     \
        }                                                                                       \
    } while (0)

#define SYSV __attribute__((sysv_abi))
using Bytes = std::vector<uint8_t>;

template <class T>
T At(const void* base, size_t offset) {
    T v;
    std::memcpy(&v, static_cast<const uint8_t*>(base) + offset, sizeof(v));
    return v;
}
template <class T>
void Set(void* base, size_t offset, T v) {
    std::memcpy(static_cast<uint8_t*>(base) + offset, &v, sizeof(v));
}

Bytes BootImage(const GameBuild& build) {
    std::ifstream in(fs::path(OSL_SOURCE_DIR) / "build" / "image" / build.folder / "boot.bin", std::ios::binary);
    const Bytes file((std::istreambuf_iterator<char>(in)), {});
    if (file.size() < 128 || std::memcmp(file.data(), "OSLBOOT1", 8) != 0) return {};
    const uint64_t size = At<uint64_t>(file.data(), 8);
    return size < file.size() ? Bytes(file.end() - static_cast<std::ptrdiff_t>(size), file.end()) : Bytes{};
}

class Memory {
public:
    explicit Memory(size_t size) : size_(size) {
#ifdef _WIN32
        data_ = static_cast<uint8_t*>(VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
#else
        void* m = mmap(nullptr, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        data_ = m == MAP_FAILED ? nullptr : static_cast<uint8_t*>(m);
#endif
    }
    ~Memory() {
#ifdef _WIN32
        if (data_) VirtualFree(data_, 0, MEM_RELEASE);
#else
        if (data_) munmap(data_, size_);
#endif
    }
    Memory(const Memory&) = delete;
    Memory& operator=(const Memory&) = delete;
    uint8_t* data() const { return data_; }

private:
    uint8_t* data_ = nullptr;
    [[maybe_unused]] size_t size_;
};

std::optional<uint64_t> Find(const Bytes& image, const char* text) {
    std::vector<int> want;
    for (const char* p = text; *p; p += *p == ' ' ? 1 : 2)
        if (*p != ' ') want.push_back(*p == '?' ? -1 : static_cast<int>(std::strtol(std::string(p, 2).c_str(), nullptr, 16)));
    std::optional<uint64_t> found;
    for (size_t at = 0; at + want.size() <= image.size(); ++at) {
        if (image[at] != want[0] || image[at + 1] != want[1]) continue;
        size_t i = 2;
        while (i < want.size() && (want[i] < 0 || image[at + i] == want[i])) ++i;
        if (i < want.size()) continue;
        if (found) return std::nullopt;
        found = at;
    }
    return found;
}

constexpr const char* kSale = "55 48 89 e5 41 57 41 56 41 55 41 54 53 50 49 89 fd e8 ?? ?? ?? ?? 48 89 c7 e8 ?? ?? ?? ?? 49 89 c6 4d 85 f6 0f 84";
constexpr const char* kScreen =
    "55 48 89 e5 41 57 41 56 53 50 49 89 ff e8 ?? ?? ?? ?? be 17 00 00 00 48 89 c7 e8 ?? ?? ?? ?? 48 89 c3 48 85 db 0f 84 ?? ?? ?? ?? 4c 8b b3 10 03 00 00";
constexpr const char* kAdd = "55 48 89 e5 41 57 41 56 41 55 41 54 53 50 48 89 f3 49 89 cc 49 89 ff 89 55 d4 48 85 db 74 75 45 8b b7 c8 02 00 00";
constexpr const char* kTakeBack = "55 48 89 e5 53 50 8b b7 cc 02 00 00 48 8d 9f 68 02 00 00 85 f6 7e 07 ff ce e8";
constexpr const char* kSetState = "66 8b 4f 5c 89 f0 31 f6 89 c2 66 89 8f 88 02 00 00 48 8b 0f 48 8b 89 d0 00 00 00 ff e1";
constexpr const char* kSetLevel = "83 fe 03 77 32 48 63 c6 40 88 f1 66 89 54 47 5c ba 00 08 00 00 c7 44 87 64 00 00 00 00 d3 e2 09 57 50";
constexpr const char* kUpdate = "55 48 89 e5 41 57 41 56 53 48 83 ec 18 4c 8b 3d ?? ?? ?? ?? 48 89 fb 49 8b 07 48 89 45 e0 f6 43 52 08 75 10";
constexpr const char* kChanged = "8b 47 54 ff c8 83 f8 02 72 08 8b 4f 50 f6 c5 80 74 03 31 c0 c3 b0 01 f7 c1 00 00 01 00 75 f5";
constexpr const char* kTotal = "55 48 89 e5 41 57 41 56 41 54 53 48 83 ec 10 49 89 fe 45 31 e4 41 8b 86 cc 02 00 00 85 c0 0f 8e";
constexpr const char* kHovered = "55 48 89 e5 41 56 53 48 83 ec 10 e8 ?? ?? ?? ?? 48 89 c7 e8 ?? ?? ?? ?? 31 db 48 85 c0 0f 84";

constexpr int kFixedItems = 34, kSlots = 20, kItemBytes = 0x50, kInfoBytes = 0x34, kGoldCap = 999999;
enum Button { kNone, kConfirm, kCancel, kBulk, kSwap };

struct World;
World* g_world = nullptr;

// Everything the sale touches: the game's objects laid out as it reads them.
struct World {
    explicit World(const Bytes& image, bool japan) : memory(image.size() + 0x10000), shift(japan ? -8 : 0) {
        const auto sale_at = Find(image, kSale), screen_at = Find(image, kScreen), add_at = Find(image, kAdd),
                   back_at = Find(image, kTakeBack), state_at = Find(image, kSetState), level_at = Find(image, kSetLevel),
                   update_at = Find(image, kUpdate), changed_at = Find(image, kChanged), total_at = Find(image, kTotal),
                   hovered_at = Find(image, kHovered);
        if (!memory.data() || !sale_at || !screen_at || !add_at || !back_at || !state_at || !level_at || !update_at || !changed_at ||
            !total_at || !hovered_at)
            return;
        std::memcpy(memory.data(), image.data(), image.size());
        code = memory.data();
        sale = *sale_at, screen = *screen_at, add = *add_at, take_back = *back_at, set_state = *state_at, set_level = *level_at;
        update = *update_at, changed = *changed_at, total = *total_at, hovered = *hovered_at;

        char error[160] = "";
        root = osl_shop_find(code, image.size(), error, sizeof(error));
        CHECK(root != 0);
        if (!root) return;
        const uint64_t closed = Target(sale + 0x9c), sort = Target(sale + 0x1c3), price = Target(total + 0x5d);
        clear = Target(sale + 0x1f5);
        fixed = Find(image, kFixedIds).value_or(0);
        CHECK(fixed != 0);
        flags = Relative(closed + 0xc);
        items_info = code + Relative(Target(sale + 0x137) + 0x1d);
        Set<const void*>(code, Relative(price + 0x13), items_info);
        Set<const void*>(code, Relative(update + 0x10), &guard);

        Replace(Target(Target(sale + 0x53) + 7), reinterpret_cast<void*>(OpenDialog));
        Replace(Target(sale + 0x6f), reinterpret_cast<void*>(Nothing));         // the dialog's text
        Replace(Target(sale + 0x224), reinterpret_cast<void*>(Nothing));        // a sound
        Replace(Target(clear + 0x57), reinterpret_cast<void*>(Nothing));        // an item's icon
        Replace(Target(add + 0x77), reinterpret_cast<void*>(Nothing));          // an item flying to the counter
        Replace(Target(take_back + 0x19), reinterpret_cast<void*>(Nothing));    // and back
        Replace(Target(Target(sort + 0x304) + 0x8e), reinterpret_cast<void*>(Allocate));
        const uint64_t insertion = Target(Target(sort + 0x304) + 0x2d);
        for (const uint64_t table : {Relative(insertion + 0x53), Relative(insertion + 0x78)})  // the item classes' destructors
            for (int i = 0; i < 2; ++i) Set(code, table + 0x10 + 8 * i, code + At<uint64_t>(code, table + 0x10 + 8 * i));
        item_table = code + Relative(insertion + 0x78) + 0x10;
        Replace(Target(sort + 0x339), reinterpret_cast<void*>(Free));
        const std::vector<uint64_t> last_calls = TailCalls(screen, 0x320);  // bulk pick, the item's description, the error sound
        CHECK(last_calls.size() == 3);
        if (last_calls.size() != 3) return;
        const uint64_t bulk = last_calls[0];
        Replace(last_calls[1], reinterpret_cast<void*>(Nothing));
        Replace(Target(bulk + 0x41), reinterpret_cast<void*>(Nothing));
        Replace(Target(bulk + 0xa0), reinterpret_cast<void*>(Refused));
        Replace(Target(bulk + 0xb4), reinterpret_cast<void*>(ShowMessage));

        objects.assign(0x20000, 0);
        uint8_t* at = objects.data();
        const auto make = [&](size_t bytes) { uint8_t* p = at; at += (bytes + 15) & ~size_t{15}; return p; };
        uint8_t *base = make(0x200), *game = make(0x200), *ui_slots = make(0x1000), *storage = make(0x400);
        ui = ui_slots, player = make(0x1300), vendor = make(0x400), sell = make(0x800), inventory = make(0x400);
        ring = make(0x800), bag = make(0x800), dialog = make(0x900);
        for (uint8_t** table : {&object_table, &list_table, &inventory_table, &sell_table, &dialog_table}) *table = make(0x400);
        for (uint8_t* table : {object_table, list_table, inventory_table, sell_table, dialog_table})
            for (int i = 0; i < 0x400; i += 8) Set(table, i, reinterpret_cast<void*>(Nothing));
        const auto own = [&](uint64_t offset) { return static_cast<void*>(code + offset); };
        for (uint8_t* table : {inventory_table, sell_table}) {
            Set(table, 0xd0, own(set_level));
            Set(table, 0xd8, table == inventory_table ? own(set_state) : reinterpret_cast<void*>(SetSellState));
            Set(table, 0xe8, own(changed));
        }
        Set(inventory_table, 0x98, reinterpret_cast<void*>(RunInventory));
        Set(sell_table, 0x98, reinterpret_cast<void*>(RunSell));
        Set(sell_table, 0x160, reinterpret_cast<void*>(OpenSell));
        Set(sell_table, 0x168, reinterpret_cast<void*>(CloseSell));
        Set(sell_table, 0x2f8 + shift, own(add));
        Set(sell_table, 0x308 + shift, own(take_back));
        Set(inventory_table, 0x200, reinterpret_cast<void*>(Pressed<kConfirm>));
        Set(inventory_table, 0x208, reinterpret_cast<void*>(Pressed<kCancel>));
        Set(inventory_table, 0x210, reinterpret_cast<void*>(Pressed<kBulk>));
        Set(inventory_table, 0x240, reinterpret_cast<void*>(Pressed<kSwap>));
        Set(list_table, 0x318 + shift, reinterpret_cast<void*>(Refresh));
        Set(list_table, 0x320 + shift, reinterpret_cast<void*>(Hovered));
        Set(list_table, 0x328 + shift, reinterpret_cast<void*>(HoveredIndex));
        Set(dialog_table, 0x160, reinterpret_cast<void*>(ShowDialog));

        last_code = std::max({sale, screen, add, set_state, update}) + 0x1000;
        Set(code, root, base);
        Set(base, 0x130, ui);
        Set(base, 0xf8, game);
        Set(game, 0x170, player);
        for (uint8_t* object : {vendor, storage}) Set(object, 0, object_table);
        for (uint8_t* list : {ring, bag}) Set(list, 0, list_table);
        Set(inventory, 0, inventory_table);
        Set(sell, 0, sell_table);
        Set(dialog, 0, dialog_table);
        Set(ui, 0x80 + 5 * 0x20, inventory);
        Set(ui, 0x80 + 0x17 * 0x20, vendor);
        Set(ui, 0x8a0, storage);
        Set(vendor, 0x310, sell);
        for (const auto& [field, value] : {std::pair{0x2b0, ring}, {0x2b8, bag}, {0x2c8, ring}, {0x2d0, bag}}) Set(inventory, field, value);
        for (uint8_t* list : {ring, bag}) Set<uint16_t>(list, 0x5c, 3);
        Set<uint8_t>(inventory, 0x38a, 1);
        Set<int32_t>(inventory, 0x28c, 1);
        Set<uint16_t>(player, 0x4cc, 0x80);
        icons.assign(kSlots, nullptr), indices.assign(kSlots, -1), selling.assign(kSlots, nullptr);
        Set(sell, 0x270, selling.data());
        Set(sell, 0x278, selling.data());
        Set(sell, 0x280, selling.data() + selling.size());
        Set(sell, 0x290, indices.data());
        Set(sell, 0x2b0, icons.data());
        Set<int32_t>(sell, 0x2c8, kSlots);
        Set<uint16_t>(sell, 0x5c, 3);
        ok = true;
    }

    // The player's items: the game's 34 fixed ones, then `ids`, all in the container the sale sorts.
    void Fill(const std::vector<int>& ids, int stack) {
        storage_items.assign((kFixedItems + ids.size()) * kItemBytes, 0);
        for (size_t i = 0; i < kFixedItems + ids.size(); ++i) {
            uint8_t* item = storage_items.data() + i * kItemBytes;
            const int id = i < kFixedItems ? At<int32_t>(code, fixed + 4 * i) : ids[i - kFixedItems];
            Set(item, 0, item_table);
            Set(item, 8, item);
            Set<int32_t>(item, 0x20, id);
            Set<int32_t>(item, 0x28, i < kFixedItems ? stack : 1);
            Set<int32_t>(item, 0x44, At<int32_t>(item, 0x28));
            Set<int32_t>(item, 0x48, -1);
        }
        Set(player, 0x508 + 0x38, storage_items.data());
        Set(player, 0x508 + 0x40, storage_items.data() + storage_items.size());
        Set(player, 0x508 + 0x48, storage_items.data() + storage_items.size());
        Set(inventory, 0x2b0, ring), Set(inventory, 0x2b8, bag);
        cursor = 0;
        g_world = this;
        Call(clear, sell, 1);
        SetSellState(sell, 3);
        Call(set_state, inventory, 10);
        Frame(kNone);
    }

    // The items the lists offer: owned, as the ring and the bag show them.
    std::vector<uint8_t*> Items() const {
        std::vector<uint8_t*> out;
        for (uint8_t *p = At<uint8_t*>(player, 0x540), *end = At<uint8_t*>(player, 0x548); p < end; p += kItemBytes) {
            const int id = At<int32_t>(p, 0x20);
            if (id && (Info(id, 0xc) <= 0 || At<int32_t>(p, 0x28) > 0)) out.push_back(p);
        }
        return out;
    }
    std::map<int, int> Owned() const {
        std::map<int, int> out;
        for (uint8_t* item : Items()) out[At<int32_t>(item, 0x20)] += Info(At<int32_t>(item, 0x20), 0xc) > 0 ? At<int32_t>(item, 0x28) : 1;
        return out;
    }
    int Info(int id, int field) const { return At<int32_t>(items_info + id * kInfoBytes, field); }
    int Gold() const { return At<int32_t>(player, 0x3ac); }
    int Count() const { return At<int32_t>(sell, 0x2cc); }
    int Total() const { return At<int32_t>(vendor, 0x328); }
    int Sell() const { return At<uint16_t>(sell, 0x5c); }
    int Screen() const { return At<uint16_t>(inventory, 0x5c); }
    bool Listening() const {
        return Screen() == 10 && At<uint16_t>(inventory, 0x5e) == 1 && Sell() == 3 && At<uint8_t>(inventory, 0x389) &&
               !(At<uint32_t>(At<uint8_t*>(inventory, 0x2b0), 0x50) & 4) && !DialogOpen();
    }
    bool DialogOpen() const { return At<uint8_t*>(ui, 0x1c0) != nullptr; }

    void Frame(Button button) {
        g_world = this;
        pressed = button;
        Watch(button);
        Call(update, inventory, 0);
        Call(update, sell, 0);
        if (DialogOpen()) StepDialog();
    }
    void Press(Button button) { Frame(button), Frame(kNone); }
    // Waits for the sale screen to take commands again.
    int Settle(int frames = 60) {
        int n = 0;
        while (!Listening() && n < frames) Frame(kNone), ++n;
        return n;
    }

    void StepDialog() {
        if (At<int32_t>(dialog, 0x54) == 2) {
            Set<uint8_t*>(ui, 0x1c0, nullptr);
            return;
        }
        const uint32_t open = At<uint32_t>(code, flags);
        if (At<uint32_t>(dialog, 0x238) & open) {
            Set<uint32_t>(dialog, 0x238, At<uint32_t>(dialog, 0x238) & ~open);
            Set<uint16_t>(dialog, 0x5c, 3);
        } else if (At<uint16_t>(dialog, 0x5c) == 3 && answer) {
            Set<int32_t>(dialog, 0x264, answer);
            Set<uint16_t>(dialog, 0x5c, 1);
        }
    }

    void Watch(Button button) {
        static const uint32_t masks[] = {0, 0x4000, 0x2000, 0x8000, OSL_SHOP_SWAP};
        char line[512];
        clock_ms += 16;
        if (osl_shop_watch_step(&watch, ReadHere, reinterpret_cast<uint64_t>(code + root), masks[button], clock_ms, line, sizeof(line)))
            lines.emplace_back(line);
    }

    int64_t Call(uint64_t offset, void* object, int64_t argument) const {
        return reinterpret_cast<SYSV int64_t (*)(void*, int64_t)>(code + offset)(object, argument);
    }
    uint64_t Relative(uint64_t displacement) const {
        return displacement + 4 + static_cast<uint64_t>(static_cast<int64_t>(At<int32_t>(code, displacement)));
    }
    uint64_t Target(uint64_t call) const {
        CHECK(code[call] == 0xe8 || code[call] == 0xe9);
        return Relative(call + 1);
    }
    std::vector<uint64_t> TailCalls(uint64_t start, size_t size) const {
        static const uint8_t epilogue[] = {0x48, 0x83, 0xc4, 0x08, 0x5b, 0x41, 0x5e, 0x41, 0x5f, 0x5d, 0xe9};
        std::vector<uint64_t> out;
        for (uint64_t at = start; at < start + size; ++at)
            if (!std::memcmp(code + at, epilogue, sizeof(epilogue))) out.push_back(Relative(at + sizeof(epilogue)));
        return out;
    }
    void Replace(uint64_t offset, void* function) const {
        const uint8_t jump[] = {0x48, 0xb8};
        std::memcpy(code + offset, jump, 2);
        Set(code, offset + 2, function);
        const uint8_t go[] = {0xff, 0xe0};
        std::memcpy(code + offset + 10, go, 2);
#ifdef _WIN32
        FlushInstructionCache(GetCurrentProcess(), code + offset, 12);
#endif
    }

    static int ReadHere(uint64_t address, void* out, size_t size) {
        if (!address) return 0;
        std::memcpy(out, reinterpret_cast<const void*>(address), size);
        return 1;
    }
    static SYSV int64_t Nothing() { return 0; }
    // The sort's buffer, with a guard on each side.
    static constexpr size_t kGuard = 0x400;
    static SYSV void* Allocate(size_t size) {
        auto* block = static_cast<uint8_t*>(std::malloc(size + 2 * kGuard));
        std::memset(block, 0xcd, size + 2 * kGuard);
        Set(block, 0, size);
        return block + kGuard;
    }
    static SYSV void Free(uint8_t* buffer) {
        if (!buffer) return;
        uint8_t* block = buffer - kGuard;
        const size_t size = At<size_t>(block, 0);
        const auto intact = [](const uint8_t* from, size_t count) {
            return std::all_of(from, from + count, [](uint8_t b) { return b == 0xcd; });
        };
        CHECK(intact(block + sizeof(size), kGuard - sizeof(size)) && intact(buffer + size, kGuard));
        std::free(block);
    }
    static SYSV int64_t Refused() { return ++g_world->refused, 0; }
    static SYSV int64_t ShowMessage() { return ++g_world->messages, 0; }
    template <Button kButton>
    static SYSV bool Pressed(void*) { return g_world->pressed == kButton; }
    static SYSV uint8_t* OpenDialog() {
        World& w = *g_world;
        ++w.dialogs;
        Set<uint16_t>(w.dialog, 0x5c, 1);
        Set<int32_t>(w.dialog, 0x54, 0);
        Set<int32_t>(w.dialog, 0x264, 0);
        Set(w.ui, 0x1c0, w.dialog);
        return w.dialog;
    }
    static SYSV void ShowDialog(uint8_t* self) { Set<uint32_t>(self, 0x238, At<uint32_t>(g_world->code, g_world->flags)); }
    static SYSV void SetSellState(uint8_t* self, int64_t state) {
        reinterpret_cast<SYSV void (*)(void*, int64_t, int64_t)>(g_world->code + g_world->set_level)(self, 0, state);
    }
    static SYSV void OpenSell(uint8_t* self) { SetSellState(self, 3); }
    static SYSV void CloseSell(uint8_t* self) { SetSellState(self, 1); }
    static SYSV void RunInventory(uint8_t* self, int64_t state) {
        World& w = *g_world;
        if (state == 10) w.Call(w.screen, self, 0);
        else if (state == 5 && At<uint32_t>(self, 0x64) >= 2) {
            uint8_t *now = At<uint8_t*>(self, 0x2b0), *other = At<uint8_t*>(self, 0x2b8);
            Set(self, 0x2b0, other), Set(self, 0x2b8, now);
            ++w.swaps;
            w.Call(w.set_state, self, At<uint16_t>(self, 0x288));
        }
    }
    static SYSV void RunSell(uint8_t* self, int64_t state) {
        World& w = *g_world;
        if (state == 5) w.Call(w.sale, self, 0);
        else if (state == 3) Set<int32_t>(w.vendor, 0x328, static_cast<int32_t>(w.Call(w.Count() ? w.total : w.hovered, self, 0)));
    }
    static SYSV void Refresh(uint8_t*, int64_t) {
        World& w = *g_world;
        ++w.refreshes;
        const int count = static_cast<int>(w.Items().size());
        w.cursor = std::clamp(w.cursor, 0, std::max(0, count - 1));
    }
    static SYSV uint8_t* Hovered(uint8_t*) {
        const std::vector<uint8_t*> items = g_world->Items();
        return static_cast<size_t>(g_world->cursor) < items.size() ? items[g_world->cursor] : nullptr;
    }
    static SYSV int64_t HoveredIndex(uint8_t*) { return g_world->cursor; }

    static constexpr const char* kFixedIds = "9e 01 00 00 9f 01 00 00 a0 01 00 00 a1 01 00 00 a2 01 00 00 f9 00 00 00";
    Memory memory;
    int shift;
    bool ok = false;
    uint8_t *code = nullptr, *items_info = nullptr;
    uint64_t sale = 0, screen = 0, add = 0, take_back = 0, set_state = 0, set_level = 0, update = 0, changed = 0, total = 0, hovered = 0,
             root = 0, flags = 0, clear = 0, fixed = 0, last_code = 0, guard = 0x5a5a5a5a, clock_ms = 1000;
    Bytes objects, storage_items;
    std::vector<uint8_t*> selling, icons;
    std::vector<int32_t> indices;
    uint8_t *ui = nullptr, *player = nullptr, *vendor = nullptr, *sell = nullptr, *inventory = nullptr, *ring = nullptr, *bag = nullptr,
            *dialog = nullptr;
    uint8_t *object_table = nullptr, *list_table = nullptr, *inventory_table = nullptr, *sell_table = nullptr, *dialog_table = nullptr,
            *item_table = nullptr;
    Button pressed = kNone;
    int cursor = 0, answer = 0, dialogs = 0, refused = 0, messages = 0, swaps = 0, refreshes = 0;
    OslShopWatch watch{};
    std::vector<std::string> lines;
};

bool Contains(const std::vector<std::string>& lines, const char* text) {
    return std::any_of(lines.begin(), lines.end(), [&](const std::string& line) { return line.find(text) != std::string::npos; });
}

// One sale of `presses` bulk picks (0: the item under the cursor), answered Yes or No, checked against the inventory before it.
void Sell(World& w, const std::vector<int>& cursors, bool yes) {
    const int gold = w.Gold(), dialogs = w.dialogs;
    std::map<int, int> expected = w.Owned();
    const std::map<int, int> before = expected;
    std::map<uint8_t*, int> picked;
    const auto sellable = [&](uint8_t* item) {
        return item && !(At<uint8_t>(item, 0x2f) & 1);
    };
    if (cursors.empty()) {
        if (uint8_t* item = World::Hovered(nullptr); sellable(item)) --expected[At<int32_t>(item, 0x20)];
    }
    for (const int cursor : cursors) {
        w.cursor = std::min<int>(cursor, static_cast<int>(w.Items().size()) - 1);
        uint8_t* item = World::Hovered(nullptr);
        const int count = w.Count();
        w.Press(kBulk);
        if (w.Count() == count + 1) --expected[At<int32_t>(item, 0x20)];
        CHECK(w.Count() <= kSlots && w.Listening());
    }
    w.Frame(kNone);
    const int total = w.Total(), count = w.Count();
    std::erase_if(expected, [](const auto& entry) { return entry.second <= 0; });
    const auto undo = [&] {
        while (w.Count()) {
            const int left = w.Count();
            w.Press(kCancel);
            CHECK(w.Count() == left - 1);
            if (w.Count() != left - 1) break;
        }
    };
    if (total <= 0) return undo();

    w.answer = 0;
    w.Press(kConfirm);
    CHECK(w.Sell() == 5 && w.dialogs == dialogs + 1 && w.DialogOpen());
    for (int i = 0; i < 30; ++i) w.Frame(i % 3 == 0 ? kConfirm : i % 3 == 1 ? kSwap : kBulk);
    CHECK(w.Sell() == 5 && w.dialogs == dialogs + 1 && w.Gold() == gold && w.Owned() == before);
    w.answer = yes ? 2 : 1;
    CHECK(w.Settle() < 10 && w.Listening());
    if (yes) {
        CHECK(w.Gold() == std::min(kGoldCap, gold + total));
        CHECK(w.Owned() == expected);
        CHECK(w.Count() == 0);
    } else {
        CHECK(w.Gold() == gold && w.Owned() == before && w.Count() == count);
        undo();
    }
    CHECK(w.Listening());
    for (uint8_t* item : w.Items()) CHECK(!(At<uint8_t>(item, 0x2f) & 1));
    const int swaps = w.swaps;
    w.Press(kSwap);
    w.Settle();
    CHECK(w.swaps == swaps + 1 && w.Listening());
}

std::vector<int> SomeIds(const World& w, size_t count, uint32_t seed) {
    std::vector<int> pool;
    for (int id = 1; id < 0x34e; ++id) {
        const int kind = w.Info(id, 4);
        if (w.Info(id, 0xc) == 0 && w.Info(id, 0x2c) > 0 && (kind == 1 || kind == 4 || kind == 9 || kind == 12)) pool.push_back(id);
    }
    std::mt19937 random(seed);
    std::vector<int> ids;
    while (ids.size() < count && !pool.empty()) ids.push_back(pool[random() % pool.size()]);
    return ids;
}

void TestSales(World& w) {
    std::vector<int> cursors;
    for (const int answer : {0, 1}) {
        w.Fill(SomeIds(w, 12, 1), 5);
        Sell(w, {}, answer);                  // one stacked item
        w.cursor = 1000, World::Refresh(nullptr, 0);
        Sell(w, {}, answer);                  // one single item
        Sell(w, {0}, answer);                 // bulk with one item
        Sell(w, {0, 0, 0, 0, 0, 0}, answer);  // a stack, one pick more than it holds
        Sell(w, {34, 35, 36, 37, 38}, answer);
    }

    w.Fill(SomeIds(w, 40, 2), 9);
    const int messages = w.messages;
    cursors.clear();
    for (int i = 0; i < kSlots + 3; ++i) cursors.push_back(34 + i);
    Sell(w, cursors, true);  // a full counter
    CHECK(w.messages == messages + 3);

    // Everything is sold, down to the last item, in consecutive sales; then the empty screen still closes.
    w.Fill(SomeIds(w, 3, 3), 1);
    for (int round = 0; round < 20 && !w.Items().empty(); ++round) {
        cursors.clear();
        for (int i = 0; i < static_cast<int>(w.Items().size()); ++i) cursors.push_back(i);
        const size_t before = w.Items().size();
        Sell(w, cursors, true);
        if (w.Items().size() == before) break;
    }
    CHECK(At<uint8_t*>(w.player, 0x548) == At<uint8_t*>(w.player, 0x540) + kFixedItems * kItemBytes);

    w.Fill({}, 0);
    CHECK(w.Items().empty());
    const int dialogs = w.dialogs, refused = w.refused, gold = w.Gold();
    w.Press(kBulk);
    w.Press(kConfirm);
    CHECK(w.dialogs == dialogs && w.refused >= refused + 1 && w.Gold() == gold && w.Listening());
    w.Press(kCancel);
    CHECK(w.Sell() == 1 && w.Screen() == 3 && At<int32_t>(w.inventory, 0x264) == 5);

    std::mt19937 random(2026);
    for (int run = 0; run < 60; ++run) {
        w.Fill(SomeIds(w, random() % 60, random()), static_cast<int>(random() % 10));
        for (int sale = 0; sale < 6 && !w.Items().empty(); ++sale) {
            cursors.clear();
            for (size_t i = random() % 24; i > 0; --i) cursors.push_back(static_cast<int>(random() % 90));
            Sell(w, cursors, random() % 4 != 0);
        }
    }

    w.Fill(SomeIds(w, 10, 4), 9);
    Set<int32_t>(w.player, 0x3ac, kGoldCap - 1);
    Sell(w, {34, 35}, true);
    CHECK(w.Gold() == kGoldCap);
    Set<int32_t>(w.player, 0x3ac, 0);
}

void TestWatch(World& w) {
    w.watch = {}, w.lines.clear();
    w.Fill(SomeIds(w, 10, 5), 5);
    for (int i = 0; i < 700; ++i) w.Frame(i % 2 ? kSwap : kNone);
    CHECK(w.lines.empty());
    CHECK(w.Settle() < 10);
    Sell(w, {34, 35, 36}, true);
    CHECK(w.lines.size() == 3 && w.lines[0] == "Shop: bulk sale started" && Contains(w.lines, "sale asked: bulk, items 3") && Contains(w.lines, "sale done: items 3") &&
          Contains(w.lines, "items left on sale 0"));
    Sell(w, {34}, false);
    CHECK(Contains(w.lines, "sale not made: items 1"));

    w.lines.clear();
    Set<uint8_t*>(w.ui, 0x80 + 0x17 * 0x20, nullptr);
    Set<uint16_t>(w.player, 0x4cc, 7);
    for (int i = 0; i < 1000; ++i) w.Watch(i % 2 ? kConfirm : kNone);
    CHECK(w.lines.size() == 1 && w.lines[0] == "Shop: left");
    Set(w.ui, 0x80 + 0x17 * 0x20, w.vendor);
    Set<uint16_t>(w.player, 0x4cc, 0x80);

    for (int i = 0; i < 60; ++i) Sell(w, {34}, false);
    CHECK(w.lines.size() == OSL_SHOP_MAX_LINES - 6);

    // A screen that stops right after Sell in Bulk, before any question, is still logged past that limit, a few times.
    w.cursor = 34;
    w.Press(kBulk);
    CHECK(w.Count() == 1);
    w.lines.clear();
    for (int i = 0; i < 400; ++i) w.Watch(i % 40 == 0 ? kConfirm : kNone);
    CHECK(w.lines.size() == 1 && Contains(w.lines, "Shop: no answer to ") && Contains(w.lines, "sale 3.0, items 1"));
    for (int stall = 0; stall < OSL_SHOP_MAX_STALLS + 2; ++stall) {
        w.Press(stall % 2 ? kBulk : kCancel);
        for (int i = 0; i < 400; ++i) w.Watch(i % 40 == 0 ? kConfirm : kNone);
    }
    CHECK(w.lines.size() == OSL_SHOP_MAX_STALLS);
}

// The tests and the log both catch a sale that never gives the screen back: the inventory is sent to another state.
void TestFrozenSale(Bytes image, bool japan) {
    const uint64_t resume = *Find(image, kSale) + 0x23e;
    CHECK(image[resume] == 0xbe && image[resume + 1] == 10);
    image[resume + 1] = 3;
    World w(image, japan);
    CHECK(w.ok);
    if (!w.ok) return;
    w.Fill(SomeIds(w, 10, 5), 5);
    for (const int cursor : {34, 35}) w.cursor = cursor, w.Press(kBulk);
    w.answer = 2;
    w.Press(kConfirm);
    CHECK(w.Settle() == 60 && !w.Listening() && w.Count() == 0);
    w.lines.clear();
    for (int i = 0; i < 400; ++i) w.Frame(i % 40 == 0 ? kConfirm : i % 40 == 20 ? kSwap : kNone);
    CHECK(w.lines.size() == 1 && Contains(w.lines, "Shop: no answer to ") && Contains(w.lines, "inventory 3."));
    for (const std::string& line : w.lines) std::printf("  %s: %s\n", g_label, line.c_str());
}

// The gold cheat's jump sits inside the sale: off it changes nothing, on it only changes the gold.
void TestCheats(World& w, size_t image_size) {
    const OslCodeRange range{0, w.last_code};
    uint8_t *stubs = w.code + image_size, *flags = stubs + OSL_CHEAT_STUBS_BYTES;
    CHECK(osl_install_cheats(w.code, image_size, &range, 1, stubs, OSL_CHEAT_STUBS_BYTES, flags, nullptr) &
          osl_cheat_bit(OSL_CHEAT_MAX_GOLD_GAIN));
    Set<int32_t>(w.player, 0x3ac, 0);
    w.Fill(SomeIds(w, 10, 6), 5);
    Sell(w, {0, 34, 35}, true);
    Sell(w, {34}, false);
    flags[OSL_CHEAT_MAX_GOLD_GAIN] = 1;
    const auto before = w.Items().size();
    w.cursor = 1000, World::Refresh(nullptr, 0);
    w.answer = 2;
    w.Press(kConfirm);
    CHECK(w.Settle() < 10 && w.Listening() && w.Items().size() == before - 1 && w.Gold() == kGoldCap);
}

void TestFind(const Bytes& image) {
    char error[160] = "";
    CHECK(osl_shop_find(nullptr, 0, error, sizeof(error)) == 0 && error[0]);
    Bytes changed = image;
    changed[*Find(image, kSale) + 0x17a] ^= 1;
    CHECK(osl_shop_find(changed.data(), changed.size(), error, sizeof(error)) == 0);
    changed = image;
    changed.insert(changed.end(), image.begin() + static_cast<std::ptrdiff_t>(*Find(image, kSale)),
                   image.begin() + static_cast<std::ptrdiff_t>(*Find(image, kSale) + 0x400));
    CHECK(osl_shop_find(changed.data(), changed.size(), error, sizeof(error)) == 0 && std::strstr(error, "2 times"));
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    int run = 0, all = 0;
    for (const GameBuild& build : SupportedBuilds()) {
        ++all;
        g_label = build.label;
        const Bytes image = BootImage(build);
        if (image.empty()) {
            std::printf("not covered: %s: DATA UNAVAILABLE (no prepared boot.bin)\n", build.label);
            continue;
        }
        TestFind(image);
        const bool japan = std::strncmp(build.folder, "CUSA01290", 9) == 0;
        TestFrozenSale(image, japan);
        World world(image, japan);
        CHECK(world.ok);
        if (!world.ok) continue;
        g_world = &world;
        TestSales(world);
        TestWatch(world);
        TestCheats(world, image.size());
        ++run;
        std::printf("Shop sale: %s: original routines run, %d dialogs answered\n", build.label, world.dialogs);
    }
    std::printf("Shop sale: %d of %d builds run on real files\n", run, all);
    if (!run) std::printf("skipped: no prepared build\n");
    std::printf("Shop tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
